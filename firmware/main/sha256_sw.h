#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

// Plain SHA-256 helpers (portable, used on the host tests too).
void sha256(const uint8_t *data, size_t len, uint8_t out[32]);
void sha256d(const uint8_t *data, size_t len, uint8_t out[32]);

// Precomputed state for hashing one 80-byte block header with many nonces.
typedef struct {
    uint32_t mid[8];   // state after the first 64 header bytes
    uint32_t w[3];     // first three words of the second block (constant per job)
    uint32_t st[8];    // state after the first three rounds of the second block
    uint32_t w16, w17; // message words 16 and 17 (do not depend on the nonce)
    uint32_t p18, p19; // parts of words 18 and 19 that do not depend on the nonce
} sha_bake_t;

// header: 80 bytes, nonce field ignored.
void sha256_bake(const uint8_t header[80], sha_bake_t *b);

// Double SHA-256 of the header with this nonce (value as stored little endian
// in header bytes 76..79). Returns true only when the top 16 bits of the hash
// (as a little-endian 256-bit number) are zero; then `hash` holds the digest
// bytes. Most nonces return false early without finishing the hash.
bool sha256d_nonce(const sha_bake_t *b, uint32_t nonce, uint8_t hash[32]);

// Difficulty helpers. `hash` is the digest byte order used by Bitcoin
// (little-endian 256-bit number).
double hash_difficulty(const uint8_t hash[32]);
double nbits_difficulty(uint32_t nbits);
