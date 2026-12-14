#include "guard_core.h"

#include <string.h>

static const uint64_t KECCAK_RC[24] = {
0x0000000000000001ULL, 0x0000000000008082ULL, 0x800000000000808aULL,
0x8000000080008000ULL, 0x000000000000808bULL, 0x0000000080000001ULL,
0x8000000080008081ULL, 0x8000000000008009ULL, 0x000000000000008aULL,
0x0000000000000088ULL, 0x0000000080008009ULL, 0x000000008000000aULL,
0x000000008000808bULL, 0x800000000000008bULL, 0x8000000000008089ULL,
0x8000000000008003ULL, 0x8000000000008002ULL, 0x8000000000000080ULL,
0x000000000000800aULL, 0x800000008000000aULL, 0x8000000080008081ULL,
0x8000000000008080ULL, 0x0000000080000001ULL, 0x8000000080008008ULL
};

static const unsigned int KECCAK_ROT[24] = {
1,  3,  6,  10, 15, 21, 28, 36, 45, 55, 2,  14,
27, 41, 56, 8,  25, 43, 62, 18, 39, 61, 20, 44
};

static const unsigned int KECCAK_PILN[24] = {
10, 7,  11, 17, 18, 3, 5,  16, 8,  21, 24, 4,
15, 23, 19, 13, 12, 2, 20, 14, 22, 9,  6,  1
};

static inline uint64_t rotl64(uint64_t x, unsigned int n) {
return (x << n) | (x >> (64U - n));
}

static void keccak_f1600(uint64_t st[25]) {
uint64_t bc[5];
for (unsigned int round = 0U; round < 24U; ++round) {
    for (unsigned int i = 0U; i < 5U; ++i) {
        bc[i] = st[i] ^ st[i + 5U] ^ st[i + 10U] ^ st[i + 15U] ^ st[i + 20U];
    }
    for (unsigned int i = 0U; i < 5U; ++i) {
        uint64_t t = bc[(i + 4U) % 5U] ^ rotl64(bc[(i + 1U) % 5U], 1U);
        for (unsigned int j = 0U; j < 25U; j += 5U) {
            st[j + i] ^= t;
        }
    }
    uint64_t t = st[1];
    for (unsigned int i = 0U; i < 24U; ++i) {
        unsigned int j = KECCAK_PILN[i];
        bc[0] = st[j];
        st[j] = rotl64(t, KECCAK_ROT[i]);
        t = bc[0];
    }
    for (unsigned int j = 0U; j < 25U; j += 5U) {
        for (unsigned int i = 0U; i < 5U; ++i) {
            bc[i] = st[j + i];
        }
        for (unsigned int i = 0U; i < 5U; ++i) {
            st[j + i] ^= (~bc[(i + 1U) % 5U]) & bc[(i + 2U) % 5U];
        }
    }
    st[0] ^= KECCAK_RC[round];
}
}

static uint64_t load64_le(const uint8_t *p) {
return ((uint64_t)p[0]) |
       ((uint64_t)p[1] << 8U) |
       ((uint64_t)p[2] << 16U) |
       ((uint64_t)p[3] << 24U) |
       ((uint64_t)p[4] << 32U) |
       ((uint64_t)p[5] << 40U) |
       ((uint64_t)p[6] << 48U) |
       ((uint64_t)p[7] << 56U);
}

static void store64_le(uint8_t *p, uint64_t v) {
p[0] = (uint8_t)(v & 0xffU);
p[1] = (uint8_t)((v >> 8U) & 0xffU);
p[2] = (uint8_t)((v >> 16U) & 0xffU);
p[3] = (uint8_t)((v >> 24U) & 0xffU);
p[4] = (uint8_t)((v >> 32U) & 0xffU);
p[5] = (uint8_t)((v >> 40U) & 0xffU);
p[6] = (uint8_t)((v >> 48U) & 0xffU);
p[7] = (uint8_t)((v >> 56U) & 0xffU);
}

void guard_sha3_256(const uint8_t *data, size_t len, uint8_t out[GUARD_HASH_BYTES]) {
enum { RATE_BYTES = 136U };
uint64_t st[25];
uint8_t block[RATE_BYTES];

memset(st, 0, sizeof(st));

while (len >= RATE_BYTES) {
    for (size_t i = 0U; i < (RATE_BYTES / 8U); ++i) {
        st[i] ^= load64_le(data + (i * 8U));
    }
    keccak_f1600(st);
    data += RATE_BYTES;
    len -= RATE_BYTES;
}

memset(block, 0, sizeof(block));
if (len > 0U && data != NULL) {
    memcpy(block, data, len);
}
block[len] ^= 0x06U;
block[RATE_BYTES - 1U] ^= 0x80U;

for (size_t i = 0U; i < (RATE_BYTES / 8U); ++i) {
    st[i] ^= load64_le(block + (i * 8U));
}
keccak_f1600(st);

for (size_t i = 0U; i < (GUARD_HASH_BYTES / 8U); ++i) {
    store64_le(out + (i * 8U), st[i]);
}
}

void guard_ring_init(guard_ring_store_t *store) {
if (store == NULL) {
    return;
}
memset(store, 0, sizeof(*store));
}

void guard_ring_append(guard_ring_store_t *store,
                   uint64_t seq,
                   uint64_t timestamp_ns,
                   uint64_t exec_ns,
                   uint64_t budget_ns,
                   int64_t sample,
                   int64_t min_bound,
                   int64_t max_bound,
                   uint32_t state,
                   uint32_t reason) {
if (store == NULL) {
    return;
}

guard_audit_entry_t *slot = &store->slots[store->write_idx];
slot->seq = seq;
slot->timestamp_ns = timestamp_ns;
slot->exec_ns = exec_ns;
slot->budget_ns = budget_ns;
slot->sample = sample;
slot->min_bound = min_bound;
slot->max_bound = max_bound;
slot->state = state;
slot->reason = reason;
memcpy(slot->prev_hash, store->head_hash, GUARD_HASH_BYTES);

uint8_t serialized[96];
memset(serialized, 0, sizeof(serialized));
store64_le(serialized + 0U, seq);
store64_le(serialized + 8U, timestamp_ns);
store64_le(serialized + 16U, exec_ns);
store64_le(serialized + 24U, budget_ns);
store64_le(serialized + 32U, (uint64_t)sample);
store64_le(serialized + 40U, (uint64_t)min_bound);
store64_le(serialized + 48U, (uint64_t)max_bound);
serialized[56] = (uint8_t)(state & 0xffU);
serialized[57] = (uint8_t)((state >> 8U) & 0xffU);
serialized[58] = (uint8_t)((state >> 16U) & 0xffU);
serialized[59] = (uint8_t)((state >> 24U) & 0xffU);
serialized[60] = (uint8_t)(reason & 0xffU);
serialized[61] = (uint8_t)((reason >> 8U) & 0xffU);
serialized[62] = (uint8_t)((reason >> 16U) & 0xffU);
serialized[63] = (uint8_t)((reason >> 24U) & 0xffU);
memcpy(serialized + 64U, slot->prev_hash, GUARD_HASH_BYTES);

guard_sha3_256(serialized, sizeof(serialized), slot->entry_hash);
memcpy(store->head_hash, slot->entry_hash, GUARD_HASH_BYTES);

store->write_idx = (store->write_idx + 1U) % GUARD_RING_SLOTS;
store->total_written += 1U;
}

const guard_audit_entry_t *guard_ring_latest(const guard_ring_store_t *store) {
if (store == NULL || store->total_written == 0U) {
    return NULL;
}
uint32_t idx = (store->write_idx + GUARD_RING_SLOTS - 1U) % GUARD_RING_SLOTS;
return &store->slots[idx];
}
