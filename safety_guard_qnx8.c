#define _POSIX_C_SOURCE 200809L

#include "guard_core.h"

#include <errno.h>
#include <inttypes.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/dispatch.h>
#include <sys/iofunc.h>
#include <sys/neutrino.h>
#include <sys/resmgr.h>
#include <sys/syspage.h>
#include <time.h>
#include <unistd.h>

#define GUARD_DEVICE_PATH "/dev/safety_guard"
#define GUARD_MAX_PULSE_TARGETS 8U
#define GUARD_FLAG_RESET 0x01U

#define PULSE_CODE_SILENCE (_PULSE_CODE_MINAVAIL + 1)
#define PULSE_CODE_OK      (_PULSE_CODE_MINAVAIL + 2)

typedef struct {
int64_t sample;
int64_t min_bound;
int64_t max_bound;
uint64_t budget_ns;
uint32_t work_iters;
uint32_t flags;
} guard_eval_req_t;

typedef struct {
uint32_t state;
uint32_t reason;
uint64_t seq;
uint64_t exec_ns;
uint64_t total_evals;
uint64_t silence_events;
uint8_t head_hash[GUARD_HASH_BYTES];
} guard_eval_resp_t;

typedef struct {
pid_t pid;
int chid;
int coid;
bool active;
} pulse_target_t;

static resmgr_connect_funcs_t g_connect_funcs;
static resmgr_io_funcs_t g_io_funcs;
static iofunc_attr_t g_attr;

static pthread_mutex_t g_state_mutex;
static guard_ring_store_t g_ring;
static guard_state_t g_state = GUARD_STATE_NOMINAL;
static guard_reason_t g_reason = GUARD_REASON_NONE;
static uint64_t g_seq = 0U;
static uint64_t g_total_evals = 0U;
static uint64_t g_silence_events = 0U;
static uint64_t g_cycles_per_sec = 0U;

static pulse_target_t g_targets[GUARD_MAX_PULSE_TARGETS];
static size_t g_target_count = 0U;
static volatile sig_atomic_t g_running = 1;

static void handle_signal(int sig) {
(void)sig;
g_running = 0;
}

static uint64_t cycles_to_ns(uint64_t delta_cycles) {
if (g_cycles_per_sec == 0U) {
    return 0U;
}
uint64_t sec = delta_cycles / g_cycles_per_sec;
uint64_t rem = delta_cycles % g_cycles_per_sec;
return (sec * 1000000000ULL) + ((rem * 1000000000ULL) / g_cycles_per_sec);
}

static uint64_t now_monotonic_ns(void) {
struct timespec ts;
if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
    return 0U;
}
return ((uint64_t)ts.tv_sec * 1000000000ULL) + (uint64_t)ts.tv_nsec;
}

static bool parse_pulse_target_token(const char *tok) {
if (tok == NULL || *tok == '\0') {
    return false;
}
char *sep = strchr(tok, ':');
if (sep == NULL) {
    return false;
}

char *endptr = NULL;
errno = 0;
long pid_val = strtol(tok, &endptr, 10);
if (errno != 0 || endptr != sep || pid_val <= 0) {
    return false;
}

errno = 0;
long chid_val = strtol(sep + 1, &endptr, 10);
if (errno != 0 || *endptr != '\0' || chid_val < 0) {
    return false;
}

if (g_target_count >= GUARD_MAX_PULSE_TARGETS) {
    return false;
}

g_targets[g_target_count].pid = (pid_t)pid_val;
g_targets[g_target_count].chid = (int)chid_val;
g_targets[g_target_count].coid = -1;
g_targets[g_target_count].active = false;
g_target_count++;
return true;
}

static bool parse_pulse_targets_arg(const char *arg) {
char buf[256];
size_t len = strlen(arg);
if (len >= sizeof(buf)) {
    return false;
}
memcpy(buf, arg, len + 1U);

char *saveptr = NULL;
char *tok = strtok_r(buf, ",", &saveptr);
while (tok != NULL) {
    if (!parse_pulse_target_token(tok)) {
        return false;
    }
    tok = strtok_r(NULL, ",", &saveptr);
}
return true;
}

static void attach_pulse_targets(void) {
for (size_t i = 0U; i < g_target_count; ++i) {
    int coid = ConnectAttach(0U, g_targets[i].pid, g_targets[i].chid,
                             _NTO_SIDE_CHANNEL, 0);
    if (coid != -1) {
        g_targets[i].coid = coid;
        g_targets[i].active = true;
    } else {
        fprintf(stderr, "WARN: ConnectAttach failed for %" PRIdMAX ":%d (%s)\n",
                (intmax_t)g_targets[i].pid, g_targets[i].chid, strerror(errno));
    }
}
}

static void detach_pulse_targets(void) {
for (size_t i = 0U; i < g_target_count; ++i) {
    if (g_targets[i].active && g_targets[i].coid != -1) {
        ConnectDetach(g_targets[i].coid);
        g_targets[i].coid = -1;
        g_targets[i].active = false;
    }
}
}

static void broadcast_pulse(int8_t code, int32_t value) {
for (size_t i = 0U; i < g_target_count; ++i) {
    if (g_targets[i].active && g_targets[i].coid != -1) {
        (void)MsgSendPulse(g_targets[i].coid, -1, code, value);
    }
}
}

static int init_prio_inherit_mutex(pthread_mutex_t *mtx) {
pthread_mutexattr_t attr;
if (pthread_mutexattr_init(&attr) != 0) {
    return -1;
}
if (pthread_mutexattr_setprotocol(&attr, PTHREAD_PRIO_INHERIT) != 0) {
    pthread_mutexattr_destroy(&attr);
    return -1;
}
int rc = pthread_mutex_init(mtx, &attr);
pthread_mutexattr_destroy(&attr);
return rc;
}

static void configure_realtime_scheduler(int prio) {
struct sched_param sp;
memset(&sp, 0, sizeof(sp));
sp.sched_priority = prio;
if (sched_setscheduler(0, SCHED_FIFO, &sp) != 0) {
    fprintf(stderr, "INFO: SCHED_FIFO prio %d not set (%s); continuing\n",
            prio, strerror(errno));
}
}

static int io_write_guard(resmgr_context_t *ctp, io_write_t *msg, RESMGR_OCB_T *ocb) {
int status = iofunc_write_verify(ctp, msg, ocb, NULL);
if (status != EOK) {
    return status;
}

if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE) {
    return ENOSYS;
}

size_t nbytes = (size_t)msg->i.nbytes;
if (nbytes != sizeof(guard_eval_req_t)) {
    return EINVAL;
}

guard_eval_req_t req;
if (resmgr_msgread(ctp, &req, sizeof(req), sizeof(msg->i)) != (ssize_t)sizeof(req)) {
    return EIO;
}

uint32_t iters = req.work_iters;
if (iters > 1000000U) {
    iters = 1000000U;
}

uint64_t start_cyc = ClockCycles();
volatile uint64_t acc = (uint64_t)req.sample ^ 0x9e3779b97f4a7c15ULL;
for (uint32_t i = 0U; i < iters; ++i) {
    acc = (acc * 6364136223846793005ULL) + (uint64_t)i + 1ULL;
}
(void)acc;
uint64_t end_cyc = ClockCycles();
uint64_t exec_ns = cycles_to_ns(end_cyc - start_cyc);

bool bounds_ok = (req.min_bound <= req.max_bound) &&
                 (req.sample >= req.min_bound) &&
                 (req.sample <= req.max_bound);
bool wcet_ok = (req.budget_ns == 0U) || (exec_ns <= req.budget_ns);
bool reset_req = ((req.flags & GUARD_FLAG_RESET) != 0U);

guard_eval_resp_t resp;
memset(&resp, 0, sizeof(resp));

bool emit_silence = false;
bool emit_ok = false;
int32_t pulse_val = 0;

pthread_mutex_lock(&g_state_mutex);

guard_state_t prev_state = g_state;
g_seq += 1U;
g_total_evals += 1U;

if (!wcet_ok) {
    g_state = GUARD_STATE_SILENCE;
    g_reason = GUARD_REASON_WCET_EXCEEDED;
    g_silence_events += 1U;
} else if (!bounds_ok) {
    g_state = GUARD_STATE_SILENCE;
    g_reason = GUARD_REASON_BOUNDS_EXCEEDED;
    g_silence_events += 1U;
} else if (reset_req && g_state == GUARD_STATE_SILENCE) {
    g_state = GUARD_STATE_NOMINAL;
    g_reason = GUARD_REASON_NONE;
}

if (prev_state == GUARD_STATE_NOMINAL && g_state == GUARD_STATE_SILENCE) {
    emit_silence = true;
    pulse_val = (int32_t)g_reason;
} else if (prev_state == GUARD_STATE_SILENCE && g_state == GUARD_STATE_NOMINAL) {
    emit_ok = true;
    pulse_val = (int32_t)g_seq;
}

guard_ring_append(&g_ring,
                  g_seq,
                  now_monotonic_ns(),
                  exec_ns,
                  req.budget_ns,
                  req.sample,
                  req.min_bound,
                  req.max_bound,
                  (uint32_t)g_state,
                  (uint32_t)g_reason);

resp.state = (uint32_t)g_state;
resp.reason = (uint32_t)g_reason;
resp.seq = g_seq;
resp.exec_ns = exec_ns;
resp.total_evals = g_total_evals;
resp.silence_events = g_silence_events;
memcpy(resp.head_hash, g_ring.head_hash, GUARD_HASH_BYTES);

pthread_mutex_unlock(&g_state_mutex);

if (emit_silence) {
    broadcast_pulse((int8_t)PULSE_CODE_SILENCE, pulse_val);
} else if (emit_ok) {
    broadcast_pulse((int8_t)PULSE_CODE_OK, pulse_val);
}

_IO_SET_WRITE_NBYTES(ctp, sizeof(req));
if (MsgReply(ctp->rcvid, (long)sizeof(resp), &resp, sizeof(resp)) == -1) {
    return errno;
}
return _RESMGR_NOREPLY;
}

int main(int argc, char **argv) {
int sched_prio = 20;

for (int i = 1; i < argc; ++i) {
    if (strcmp(argv[i], "--pulse-target") == 0 && (i + 1) < argc) {
        if (!parse_pulse_targets_arg(argv[++i])) {
            fprintf(stderr, "ERROR: Invalid --pulse-target specification\n");
            return EXIT_FAILURE;
        }
    } else if (strcmp(argv[i], "--prio") == 0 && (i + 1) < argc) {
        sched_prio = atoi(argv[++i]);
    } else {
        fprintf(stderr, "Usage: %s [--pulse-target <pid>:<chid>[,...]] [--prio <n>]\n",
                argv[0]);
        return EXIT_FAILURE;
    }
}

struct sigaction sa;
memset(&sa, 0, sizeof(sa));
sa.sa_handler = handle_signal;
sigaction(SIGINT, &sa, NULL);
sigaction(SIGTERM, &sa, NULL);

g_cycles_per_sec = SYSPAGE_ENTRY(qtime)->cycles_per_sec;
guard_ring_init(&g_ring);

if (init_prio_inherit_mutex(&g_state_mutex) != 0) {
    fprintf(stderr, "ERROR: Failed to initialize PTHREAD_PRIO_INHERIT mutex\n");
    return EXIT_FAILURE;
}

configure_realtime_scheduler(sched_prio);
attach_pulse_targets();

dispatch_t *dpp = dispatch_create();
if (dpp == NULL) {
    perror("dispatch_create");
    detach_pulse_targets();
    return EXIT_FAILURE;
}

resmgr_attr_t resmgr_attr;
memset(&resmgr_attr, 0, sizeof(resmgr_attr));
resmgr_attr.nparts_max = 1;
resmgr_attr.msg_max_size = 2048;

iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &g_connect_funcs,
                 _RESMGR_IO_NFUNCS, &g_io_funcs);
g_io_funcs.write = io_write_guard;

iofunc_attr_init(&g_attr, S_IFNAM | 0666, NULL, NULL);

int id = resmgr_attach(dpp, &resmgr_attr, GUARD_DEVICE_PATH, _FTYPE_ANY, 0,
                       &g_connect_funcs, &g_io_funcs, &g_attr);
if (id == -1) {
    perror("resmgr_attach");
    dispatch_destroy(dpp);
    detach_pulse_targets();
    return EXIT_FAILURE;
}

dispatch_context_t *ctp = dispatch_context_alloc(dpp);
if (ctp == NULL) {
    perror("dispatch_context_alloc");
    resmgr_detach(dpp, id, _RESMGR_DETACH_ALL);
    dispatch_destroy(dpp);
    detach_pulse_targets();
    return EXIT_FAILURE;
}

fprintf(stdout, "safety_guard ready on %s (cycles_per_sec=%" PRIu64 ", targets=%zu)\n",
        GUARD_DEVICE_PATH, g_cycles_per_sec, g_target_count);
fflush(stdout);

while (g_running) {
    if (dispatch_block(ctp) == NULL) {
        if (errno == EINTR) {
            continue;
        }
        perror("dispatch_block");
        break;
    }
    dispatch_handler(ctp);
}

resmgr_detach(dpp, id, _RESMGR_DETACH_ALL);
dispatch_context_free(ctp);
dispatch_destroy(dpp);
detach_pulse_targets();
pthread_mutex_destroy(&g_state_mutex);

return EXIT_SUCCESS;
}
