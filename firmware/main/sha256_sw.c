#include "sha256_sw.h"
#include <string.h>

#ifdef ESP_PLATFORM
#include "esp_attr.h"
#define HOT IRAM_ATTR
#else
#define HOT
#endif

static const uint32_t K[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};

static const uint32_t IV[8] = {
    0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19,
};

#define ROTR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))
#define BS0(x) (ROTR(x, 2) ^ ROTR(x, 13) ^ ROTR(x, 22))
#define BS1(x) (ROTR(x, 6) ^ ROTR(x, 11) ^ ROTR(x, 25))
#define SS0(x) (ROTR(x, 7) ^ ROTR(x, 18) ^ ((x) >> 3))
#define SS1(x) (ROTR(x, 17) ^ ROTR(x, 19) ^ ((x) >> 10))
#define CH(x, y, z) (((x) & (y)) ^ (~(x) & (z)))
#define MAJ(x, y, z) (((x) & (y)) | ((z) & ((x) | (y))))

static inline uint32_t be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static inline void put_be32(uint8_t *p, uint32_t v)
{
    p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v;
}

#define ROUND(a, b, c, d, e, f, g, h, i, wi)                         \
    do {                                                             \
        uint32_t t1 = h + BS1(e) + CH(e, f, g) + K[i] + (wi);         \
        uint32_t t2 = BS0(a) + MAJ(a, b, c);                          \
        d += t1;                                                     \
        h = t1 + t2;                                                 \
    } while (0)

// Generic compression of one block given as 16 big-endian words.
static void HOT compress(uint32_t st[8], const uint32_t in[16])
{
    uint32_t w[64];
    memcpy(w, in, 64);
    for (int i = 16; i < 64; i++) w[i] = SS1(w[i - 2]) + w[i - 7] + SS0(w[i - 15]) + w[i - 16];
    uint32_t a = st[0], b = st[1], c = st[2], d = st[3], e = st[4], f = st[5], g = st[6], h = st[7];
    for (int i = 0; i < 64; i += 8) {
        ROUND(a, b, c, d, e, f, g, h, i + 0, w[i + 0]);
        ROUND(h, a, b, c, d, e, f, g, i + 1, w[i + 1]);
        ROUND(g, h, a, b, c, d, e, f, i + 2, w[i + 2]);
        ROUND(f, g, h, a, b, c, d, e, i + 3, w[i + 3]);
        ROUND(e, f, g, h, a, b, c, d, i + 4, w[i + 4]);
        ROUND(d, e, f, g, h, a, b, c, i + 5, w[i + 5]);
        ROUND(c, d, e, f, g, h, a, b, i + 6, w[i + 6]);
        ROUND(b, c, d, e, f, g, h, a, i + 7, w[i + 7]);
    }
    st[0] += a; st[1] += b; st[2] += c; st[3] += d;
    st[4] += e; st[5] += f; st[6] += g; st[7] += h;
}

void sha256(const uint8_t *data, size_t len, uint8_t out[32])
{
    uint32_t st[8];
    memcpy(st, IV, sizeof(st));
    uint32_t w[16];
    size_t off = 0;
    while (len - off >= 64) {
        for (int i = 0; i < 16; i++) w[i] = be32(data + off + 4 * i);
        compress(st, w);
        off += 64;
    }
    uint8_t blk[128];
    size_t rem = len - off;
    memset(blk, 0, sizeof(blk));
    memcpy(blk, data + off, rem);
    blk[rem] = 0x80;
    size_t total = (rem + 9 <= 64) ? 64 : 128;
    uint64_t bits = (uint64_t)len * 8;
    for (int i = 0; i < 8; i++) blk[total - 1 - i] = (uint8_t)(bits >> (8 * i));
    for (size_t b = 0; b < total; b += 64) {
        for (int i = 0; i < 16; i++) w[i] = be32(blk + b + 4 * i);
        compress(st, w);
    }
    for (int i = 0; i < 8; i++) put_be32(out + 4 * i, st[i]);
}

void sha256d(const uint8_t *data, size_t len, uint8_t out[32])
{
    uint8_t tmp[32];
    sha256(data, len, tmp);
    sha256(tmp, 32, out);
}

void sha256_bake(const uint8_t header[80], sha_bake_t *b)
{
    uint32_t w[16];
    memcpy(b->mid, IV, sizeof(b->mid));
    for (int i = 0; i < 16; i++) w[i] = be32(header + 4 * i);
    compress(b->mid, w);
    b->w[0] = be32(header + 64);
    b->w[1] = be32(header + 68);
    b->w[2] = be32(header + 72);
    uint32_t a = b->mid[0], bb = b->mid[1], c = b->mid[2], d = b->mid[3];
    uint32_t e = b->mid[4], f = b->mid[5], g = b->mid[6], h = b->mid[7];
    ROUND(a, bb, c, d, e, f, g, h, 0, b->w[0]);
    ROUND(h, a, bb, c, d, e, f, g, 1, b->w[1]);
    ROUND(g, h, a, bb, c, d, e, f, 2, b->w[2]);
    // after three rounds the working variables are rotated by three
    b->st[0] = f; b->st[1] = g; b->st[2] = h; b->st[3] = a;
    b->st[4] = bb; b->st[5] = c; b->st[6] = d; b->st[7] = e;
    // words 4..15 of the second block are fixed (padding), so part of the
    // message schedule is the same for every nonce
    b->w16 = SS0(b->w[1]) + b->w[0];
    b->w17 = SS1(640u) + SS0(b->w[2]) + b->w[1];
    b->p18 = SS1(b->w16) + b->w[2];
    b->p19 = SS1(b->w17) + SS0(0x80000000u);
}

static inline uint32_t bswap32(uint32_t v)
{
    return (v >> 24) | ((v >> 8) & 0xff00) | ((v << 8) & 0xff0000) | (v << 24);
}

bool HOT sha256d_nonce(const sha_bake_t *b, uint32_t nonce, uint8_t hash[32])
{
    // Message schedule of the second header block, written out: words 4..15
    // are padding constants, so most terms vanish (words 5..14 are zero).
    uint32_t w[64];
    const uint32_t w3 = bswap32(nonce);
    w[3] = w3;
    w[4] = 0x80000000u;
    w[16] = b->w16;
    w[17] = b->w17;
    w[18] = b->p18 + SS0(w3);
    w[19] = b->p19 + w3;
    w[20] = SS1(w[18]) + 0x80000000u;
    w[21] = SS1(w[19]);
    w[22] = SS1(w[20]) + 640u;
    w[23] = SS1(w[21]) + w[16];
    w[24] = SS1(w[22]) + w[17];
    w[25] = SS1(w[23]) + w[18];
    w[26] = SS1(w[24]) + w[19];
    w[27] = SS1(w[25]) + w[20];
    w[28] = SS1(w[26]) + w[21];
    w[29] = SS1(w[27]) + w[22];
    w[30] = SS1(w[28]) + w[23] + SS0(640u);
    w[31] = SS1(w[29]) + w[24] + SS0(w[16]) + 640u;
#pragma GCC unroll 32
    for (int i = 32; i < 64; i++) w[i] = SS1(w[i - 2]) + w[i - 7] + SS0(w[i - 15]) + w[i - 16];

    uint32_t a = b->st[0], bb = b->st[1], c = b->st[2], d = b->st[3];
    uint32_t e = b->st[4], f = b->st[5], g = b->st[6], h = b->st[7];
    // rounds 3..63; variable naming follows the rotation. Rounds 5..15 use a
    // zero word (or 640 for round 15), written as constants.
    ROUND(a, bb, c, d, e, f, g, h, 3, w3);
    ROUND(h, a, bb, c, d, e, f, g, 4, 0x80000000u);
    ROUND(g, h, a, bb, c, d, e, f, 5, 0);
    ROUND(f, g, h, a, bb, c, d, e, 6, 0);
    ROUND(e, f, g, h, a, bb, c, d, 7, 0);
    ROUND(d, e, f, g, h, a, bb, c, 8, 0);
    ROUND(c, d, e, f, g, h, a, bb, 9, 0);
    ROUND(bb, c, d, e, f, g, h, a, 10, 0);
    ROUND(a, bb, c, d, e, f, g, h, 11, 0);
    ROUND(h, a, bb, c, d, e, f, g, 12, 0);
    ROUND(g, h, a, bb, c, d, e, f, 13, 0);
    ROUND(f, g, h, a, bb, c, d, e, 14, 0);
    ROUND(e, f, g, h, a, bb, c, d, 15, 640u);
#pragma GCC unroll 6
    for (int i = 16; i < 64; i += 8) {
        ROUND(d, e, f, g, h, a, bb, c, i + 0, w[i + 0]);
        ROUND(c, d, e, f, g, h, a, bb, i + 1, w[i + 1]);
        ROUND(bb, c, d, e, f, g, h, a, i + 2, w[i + 2]);
        ROUND(a, bb, c, d, e, f, g, h, i + 3, w[i + 3]);
        ROUND(h, a, bb, c, d, e, f, g, i + 4, w[i + 4]);
        ROUND(g, h, a, bb, c, d, e, f, i + 5, w[i + 5]);
        ROUND(f, g, h, a, bb, c, d, e, i + 6, w[i + 6]);
        ROUND(e, f, g, h, a, bb, c, d, i + 7, w[i + 7]);
    }
    // 61 rounds were applied from round 3; the mapping is shifted by 5
    uint32_t x[64];
    x[0] = b->mid[0] + d; x[1] = b->mid[1] + e; x[2] = b->mid[2] + f; x[3] = b->mid[3] + g;
    x[4] = b->mid[4] + h; x[5] = b->mid[5] + a; x[6] = b->mid[6] + bb; x[7] = b->mid[7] + c;

    // second hash: words 8..15 are padding (0x80000000, zeros, 256)
    x[16] = SS0(x[1]) + x[0];
    x[17] = SS1(256u) + SS0(x[2]) + x[1];
    x[18] = SS1(x[16]) + SS0(x[3]) + x[2];
    x[19] = SS1(x[17]) + SS0(x[4]) + x[3];
    x[20] = SS1(x[18]) + SS0(x[5]) + x[4];
    x[21] = SS1(x[19]) + SS0(x[6]) + x[5];
    x[22] = SS1(x[20]) + 256u + SS0(x[7]) + x[6];
    x[23] = SS1(x[21]) + x[16] + SS0(0x80000000u) + x[7];
    x[24] = SS1(x[22]) + x[17] + 0x80000000u;
    x[25] = SS1(x[23]) + x[18];
    x[26] = SS1(x[24]) + x[19];
    x[27] = SS1(x[25]) + x[20];
    x[28] = SS1(x[26]) + x[21];
    x[29] = SS1(x[27]) + x[22];
    x[30] = SS1(x[28]) + x[23] + SS0(256u);
    x[31] = SS1(x[29]) + x[24] + SS0(x[16]) + 256u;
#pragma GCC unroll 32
    for (int k = 32; k < 64; k++) x[k] = SS1(x[k - 2]) + x[k - 7] + SS0(x[k - 15]) + x[k - 16];

    uint32_t A = IV[0], B = IV[1], C = IV[2], D = IV[3], E = IV[4], F = IV[5], G = IV[6], H = IV[7];
    ROUND(A, B, C, D, E, F, G, H, 0, x[0]);
    ROUND(H, A, B, C, D, E, F, G, 1, x[1]);
    ROUND(G, H, A, B, C, D, E, F, 2, x[2]);
    ROUND(F, G, H, A, B, C, D, E, 3, x[3]);
    ROUND(E, F, G, H, A, B, C, D, 4, x[4]);
    ROUND(D, E, F, G, H, A, B, C, 5, x[5]);
    ROUND(C, D, E, F, G, H, A, B, 6, x[6]);
    ROUND(B, C, D, E, F, G, H, A, 7, x[7]);
    ROUND(A, B, C, D, E, F, G, H, 8, 0x80000000u);
    ROUND(H, A, B, C, D, E, F, G, 9, 0);
    ROUND(G, H, A, B, C, D, E, F, 10, 0);
    ROUND(F, G, H, A, B, C, D, E, 11, 0);
    ROUND(E, F, G, H, A, B, C, D, 12, 0);
    ROUND(D, E, F, G, H, A, B, C, 13, 0);
    ROUND(C, D, E, F, G, H, A, B, 14, 0);
    ROUND(B, C, D, E, F, G, H, A, 15, 256u);
#pragma GCC unroll 5
    for (int k = 16; k < 56; k += 8) {
        ROUND(A, B, C, D, E, F, G, H, k + 0, x[k + 0]);
        ROUND(H, A, B, C, D, E, F, G, k + 1, x[k + 1]);
        ROUND(G, H, A, B, C, D, E, F, k + 2, x[k + 2]);
        ROUND(F, G, H, A, B, C, D, E, k + 3, x[k + 3]);
        ROUND(E, F, G, H, A, B, C, D, k + 4, x[k + 4]);
        ROUND(D, E, F, G, H, A, B, C, k + 5, x[k + 5]);
        ROUND(C, D, E, F, G, H, A, B, k + 6, x[k + 6]);
        ROUND(B, C, D, E, F, G, H, A, k + 7, x[k + 7]);
    }
    ROUND(A, B, C, D, E, F, G, H, 56, x[56]);
    ROUND(H, A, B, C, D, E, F, G, 57, x[57]);
    ROUND(G, H, A, B, C, D, E, F, 58, x[58]);
    ROUND(F, G, H, A, B, C, D, E, 59, x[59]);
    ROUND(E, F, G, H, A, B, C, D, 60, x[60]);
    // Round 60 wrote the new "e" into H, and rounds 61..63 leave H alone, so
    // the final digest word 7 is already known: IV[7] + H.
    uint32_t h7 = IV[7] + H;
    if ((h7 & 0xffff) != 0) return false;
    ROUND(D, E, F, G, H, A, B, C, 61, x[61]);
    ROUND(C, D, E, F, G, H, A, B, 62, x[62]);
    ROUND(B, C, D, E, F, G, H, A, 63, x[63]);
    uint32_t out[8] = { IV[0] + A, IV[1] + B, IV[2] + C, IV[3] + D, IV[4] + E, IV[5] + F, IV[6] + G, IV[7] + H };
    for (int k = 0; k < 8; k++) put_be32(hash + 4 * k, out[k]);
    return true;
}

double hash_difficulty(const uint8_t hash[32])
{
    // value of the little-endian 256-bit number, as a double
    double v = 0;
    for (int i = 31; i >= 0; i--) v = v * 256.0 + hash[i];
    if (v <= 0) v = 1;
    // difficulty 1 target = 0xffff * 2^208
    return 26959535291011309493156476344723991336010898738574164086137773096960.0 / v;
}

double nbits_difficulty(uint32_t nbits)
{
    int exp = nbits >> 24;
    double mant = nbits & 0x00ffffff;
    if (mant == 0) return 0;
    double target = mant;
    for (int i = 3; i < exp; i++) target *= 256.0;
    for (int i = exp; i < 3; i++) target /= 256.0;
    return 26959535291011309493156476344723991336010898738574164086137773096960.0 / target;
}
