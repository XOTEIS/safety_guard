#define _POSIX_C_SOURCE 200809L

#include "guard_core.h"

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/iomsg.h>
#include <sys/neutrino.h>
#include <sys/syspage.h>
#include <time.h>
#include <unistd.h>

#define GUARD_DEVICE_PATH "/dev/safety_guard"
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
io_write_t hdr;
guard_eval_req_t payload;
} guard_write_msg_t;

static uint64_t cycles_to_ns(uint64_t delta_cycles, uint64_t cycles_per_sec) {
if (cycles_per_sec == 0U) {
    return 0U;
}
uint64_t sec = delta_cycles / cycles_per_sec;
uint64_t rem = delta_cycles % cycles_per_sec;
return (sec * 1000000000ULL) + ((rem * 1000000000ULL) / cycles_per_sec);
}

static bool parse_bounds(const char *arg, int64_t *min_out, int64_t *max_out) {
char *sep = strchr(arg, ':');
if (sep == NULL) {
    return false;
}
char *endptr = NULL;
errno = 0;
long long min_v = strtoll(arg, &endptr, 10);
if (errno != 0 || endptr != sep) {
    return false;
}
errno = 0;
long long max_v = strtoll(sep + 1, &endptr, 10);
if (errno != 0 || *endptr != '\0') {
    return false;
}
*min_out = (int64_t)min_v;
*max_out = (int64_t)max_v;
return true;
}

static void run_pulse_listener(uint64_t hold_ms) {
int chid = ChannelCreate(_NTO_CHF_PRIVATE);
if (chid == -1) {
    perror("ChannelCreate");
    exit(EXIT_FAILURE);
}

fprintf(stderr, "PULSE_LISTENER pid=%" PRIdMAX " chid=%d arg=--pulse-target %" PRIdMAX ":%d\n",
        (intmax_t)getpid(), chid, (intmax_t)getpid(), chid);
fflush(stderr);

struct timespec start_ts;
clock_gettime(CLOCK_MONOTONIC, &start_ts);
uint64_t start_ns = ((uint64_t)start_ts.tv_sec * 1000000000ULL) + (uint64_t)start_ts.tv_nsec;
uint64_t deadline_ns = start_ns + (hold_ms * 1000000ULL);

uint64_t silence_rx = 0U;
uint64_t ok_rx = 0U;

while (1) {
    struct timespec now_ts;
    clock_gettime(CLOCK_MONOTONIC, &now_ts);
    uint64_t now_ns = ((uint64_t)now_ts.tv_sec * 1000000000ULL) + (uint64_t)now_ts.tv_nsec;
    if (now_ns >= deadline_ns) {
        break;
    }

    uint64_t rem_ns = deadline_ns - now_ns;
    TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_RECEIVE, NULL, &rem_ns, NULL);

    struct _pulse pulse;
    int rc = MsgReceivePulse(chid, &pulse, sizeof(pulse), NULL);
    if (rc == 0) {
        if (pulse.code == PULSE_CODE_SILENCE) {
            silence_rx++;
            fprintf(stdout, "PULSE RX type=SILENCE code=%d val=%d\n",
                    pulse.code, pulse.value.sival_int);
        } else if (pulse.code == PULSE_CODE_OK) {
            ok_rx++;
            fprintf(stdout, "PULSE RX type=OK code=%d val=%d\n",
                    pulse.code, pulse.value.sival_int);
        }
        fflush(stdout);
    } else if (errno == ETIMEDOUT) {
        break;
    }
}

fprintf(stdout, "PULSE_SUMMARY pid=%" PRIdMAX " chid=%d silence_rx=%" PRIu64 " ok_rx=%" PRIu64 "\n",
        (intmax_t)getpid(), chid, silence_rx, ok_rx);
fflush(stdout);
ChannelDestroy(chid);
}

int main(int argc, char **argv) {
uint64_t iters = 100U;
int64_t sample = 100;
int64_t min_bound = -500;
int64_t max_bound = 500;
uint64_t budget_ns = 5000000ULL;
uint32_t work_iters = 50U;
uint32_t flags = 0U;
uint64_t hold_ms = 0U;
const char *label = "client";

for (int i = 1; i < argc; ++i) {
    if (strcmp(argv[i], "--iters") == 0 && (i + 1) < argc) {
        iters = strtoull(argv[++i], NULL, 10);
    } else if (strcmp(argv[i], "--sample") == 0 && (i + 1) < argc) {
        sample = strtoll(argv[++i], NULL, 10);
    } else if (strcmp(argv[i], "--bounds") == 0 && (i + 1) < argc) {
        if (!parse_bounds(argv[++i], &min_bound, &max_bound)) {
            fprintf(stderr, "ERROR: Invalid --bounds format (expected min:max)\n");
            return EXIT_FAILURE;
        }
    } else if (strcmp(argv[i], "--budget-ns") == 0 && (i + 1) < argc) {
        budget_ns = strtoull(argv[++i], NULL, 10);
    } else if (strcmp(argv[i], "--work-iters") == 0 && (i + 1) < argc) {
        work_iters = (uint32_t)strtoul(argv[++i], NULL, 10);
    } else if (strcmp(argv[i], "--reset") == 0) {
        flags |= GUARD_FLAG_RESET;
    } else if (strcmp(argv[i], "--hold-ms") == 0 && (i + 1) < argc) {
        hold_ms = strtoull(argv[++i], NULL, 10);
    } else if (strcmp(argv[i], "--label") == 0 && (i + 1) < argc) {
        label = argv[++i];
    } else {
        fprintf(stderr,
                "Usage: %s [--iters N] [--sample V] [--bounds MIN:MAX] [--budget-ns NS]\n"
                "          [--work-iters N] [--reset] [--hold-ms MS] [--label NAME]\n",
                argv[0]);
        return EXIT_FAILURE;
    }
}

if (iters == 0U) {
    run_pulse_listener(hold_ms > 0U ? hold_ms : 5000U);
    return EXIT_SUCCESS;
}

int fd = open(GUARD_DEVICE_PATH, O_WRONLY);
if (fd == -1) {
    perror("open " GUARD_DEVICE_PATH);
    return EXIT_FAILURE;
}

uint64_t cycles_per_sec = SYSPAGE_ENTRY(qtime)->cycles_per_sec;
uint64_t min_rtt_ns = UINT64_MAX;
uint64_t max_rtt_ns = 0U;
uint64_t sum_rtt_ns = 0U;
uint64_t silence_hits = 0U;

guard_eval_resp_t last_resp;
memset(&last_resp, 0, sizeof(last_resp));

guard_write_msg_t msg;
memset(&msg, 0, sizeof(msg));
msg.hdr.type = _IO_WRITE;
msg.hdr.combine_len = sizeof(msg.hdr);
msg.hdr.nbytes = sizeof(msg.payload);
msg.hdr.xtype = _IO_XTYPE_NONE;

msg.payload.sample = sample;
msg.payload.min_bound = min_bound;
msg.payload.max_bound = max_bound;
msg.payload.budget_ns = budget_ns;
msg.payload.work_iters = work_iters;
msg.payload.flags = flags;

for (uint64_t i = 0U; i < iters; ++i) {
    uint64_t t0 = ClockCycles();
    long rc = MsgSend(fd, &msg, sizeof(msg), &last_resp, sizeof(last_resp));
    uint64_t t1 = ClockCycles();

    if (rc == -1) {
        perror("MsgSend");
        close(fd);
        return EXIT_FAILURE;
    }

    uint64_t rtt_ns = cycles_to_ns(t1 - t0, cycles_per_sec);
    if (rtt_ns < min_rtt_ns) {
        min_rtt_ns = rtt_ns;
    }
    if (rtt_ns > max_rtt_ns) {
        max_rtt_ns = rtt_ns;
    }
    sum_rtt_ns += rtt_ns;

    if (last_resp.state == (uint32_t)GUARD_STATE_SILENCE) {
        silence_hits++;
    }
}

uint64_t avg_rtt_ns = sum_rtt_ns / iters;
uint64_t jitter_ns = (max_rtt_ns >= min_rtt_ns) ? (max_rtt_ns - min_rtt_ns) : 0U;

fprintf(stdout,
        "SUMMARY label=%s iters=%" PRIu64 " min_ns=%" PRIu64 " avg_ns=%" PRIu64
        " max_ns=%" PRIu64 " jitter_ns=%" PRIu64 " state=%u reason=%u silence_hits=%" PRIu64 "\n",
        label, iters, min_rtt_ns, avg_rtt_ns, max_rtt_ns, jitter_ns,
        last_resp.state, last_resp.reason, silence_hits);
fflush(stdout);

close(fd);
return EXIT_SUCCESS;
}
