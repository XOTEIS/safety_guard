#include "guard_core.h"

#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static int hex_matches(const uint8_t hash[GUARD_HASH_BYTES], const char *expected_hex) {
char buf[(GUARD_HASH_BYTES * 2U) + 1U];
for (size_t i = 0U; i < GUARD_HASH_BYTES; ++i) {
    snprintf(buf + (i * 2U), 3U, "%02x", hash[i]);
}
return strcmp(buf, expected_hex) == 0;
}

int main(void) {
uint8_t digest[GUARD_HASH_BYTES];
guard_sha3_256((const uint8_t *)"", 0U, digest);
if (!hex_matches(digest,
                 "a7ffc6f8bf1ed76651c14756a061d662f580ff4de43b49fa82d80a4b80f8434a")) {
    fprintf(stderr, "FAIL: SHA3-256 empty string vector mismatch\n");
    return 1;
}

guard_sha3_256((const uint8_t *)"abc", 3U, digest);
if (!hex_matches(digest,
                 "3a985da74fe225b2045c172d6bd390bd855f086e3e9d525b46bfe24511431532")) {
    fprintf(stderr, "FAIL: SHA3-256 'abc' vector mismatch\n");
    return 1;
}

static guard_ring_store_t ring;
guard_ring_init(&ring);

uint8_t prev[GUARD_HASH_BYTES];
memset(prev, 0, sizeof(prev));

for (uint64_t seq = 1U; seq <= 600U; ++seq) {
    guard_ring_append(&ring,
                      seq,
                      seq * 1000ULL,
                      250ULL,
                      5000000ULL,
                      (int64_t)(seq % 100U),
                      -500,
                      500,
                      (uint32_t)GUARD_STATE_NOMINAL,
                      (uint32_t)GUARD_REASON_NONE);

    const guard_audit_entry_t *latest = guard_ring_latest(&ring);
    if (latest == NULL || latest->seq != seq) {
        fprintf(stderr, "FAIL: Ring latest sequence mismatch at %" PRIu64 "\n", seq);
        return 1;
    }
    if (memcmp(latest->prev_hash, prev, GUARD_HASH_BYTES) != 0) {
        fprintf(stderr, "FAIL: Hash chain broken at seq %" PRIu64 "\n", seq);
        return 1;
    }
    memcpy(prev, latest->entry_hash, GUARD_HASH_BYTES);
}

if (ring.total_written != 600U) {
    fprintf(stderr, "FAIL: Expected total_written=600, got %" PRIu64 "\n", ring.total_written);
    return 1;
}

printf("PASS: test_guard_core (FIPS 202 SHA3-256 vectors + 600-write ring rollover)\n");
return 0;
}
