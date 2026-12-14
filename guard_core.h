#ifndef GUARD_CORE_H
#define GUARD_CORE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define GUARD_RING_SLOTS 256U
#define GUARD_HASH_BYTES 32U

typedef enum {
GUARD_STATE_NOMINAL = 0U,
GUARD_STATE_SILENCE = 1U
} guard_state_t;

typedef enum {
GUARD_REASON_NONE = 0U,
GUARD_REASON_WCET_EXCEEDED = 1U,
GUARD_REASON_BOUNDS_EXCEEDED = 2U
} guard_reason_t;

typedef struct {
uint64_t seq;
uint64_t timestamp_ns;
uint64_t exec_ns;
uint64_t budget_ns;
int64_t sample;
int64_t min_bound;
int64_t max_bound;
uint32_t state;
uint32_t reason;
uint8_t prev_hash[GUARD_HASH_BYTES];
uint8_t entry_hash[GUARD_HASH_BYTES];
} guard_audit_entry_t;

typedef struct {
guard_audit_entry_t slots[GUARD_RING_SLOTS];
uint8_t head_hash[GUARD_HASH_BYTES];
uint64_t total_written;
uint32_t write_idx;
} guard_ring_store_t;

void guard_sha3_256(const uint8_t *data, size_t len, uint8_t out[GUARD_HASH_BYTES]);
void guard_ring_init(guard_ring_store_t *store);
void guard_ring_append(guard_ring_store_t *store,
                   uint64_t seq,
                   uint64_t timestamp_ns,
                   uint64_t exec_ns,
                   uint64_t budget_ns,
                   int64_t sample,
                   int64_t min_bound,
                   int64_t max_bound,
                   uint32_t state,
                   uint32_t reason);
const guard_audit_entry_t *guard_ring_latest(const guard_ring_store_t *store);

#ifdef __cplusplus
}
#endif

#endif /* GUARD_CORE_H */
