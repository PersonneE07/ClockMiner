// Host tests for the mining core: SHA-256, nonce fast path, stratum header.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "sha256_sw.h"
#include "stratum_job.h"
#include "cJSON.h"

static int fails = 0, checks = 0;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static void rev(uint8_t *b, int n) { for (int i = 0; i < n / 2; i++) { uint8_t t = b[i]; b[i] = b[n - 1 - i]; b[n - 1 - i] = t; } }

static void hex_rev(const char *hex, uint8_t *out) { hex_to_bytes(hex, out, 32); rev(out, 32); }

static void put_le32(uint8_t *p, uint32_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }

static void make_header(uint8_t h[80], uint32_t ver, const char *prev_disp, const char *root_disp, uint32_t t, uint32_t bits, uint32_t nonce)
{
    put_le32(h, ver);
    if (prev_disp) hex_rev(prev_disp, h + 4); else memset(h + 4, 0, 32);
    hex_rev(root_disp, h + 36);
    put_le32(h + 68, t); put_le32(h + 72, bits); put_le32(h + 76, nonce);
}

static void disp_hash(const uint8_t hash[32], char out[65]) { uint8_t r[32]; memcpy(r, hash, 32); rev(r, 32); bytes_to_hex(r, 32, out); }

static char *read_file(const char *p)
{
    FILE *f = fopen(p, "rb"); if (!f) return NULL;
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    char *b = malloc(n + 1); if (fread(b, 1, n, f) != (size_t)n) n = 0; b[n] = 0; fclose(f); return b;
}

int main(int argc, char **argv)
{
    uint8_t out[32]; char hx[65];
    sha256((const uint8_t *)"abc", 3, out); bytes_to_hex(out, 32, hx);
    CHECK(!strcmp(hx, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"), "sha256(abc)=%s", hx);
    const char *q = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    sha256((const uint8_t *)q, strlen(q), out); bytes_to_hex(out, 32, hx);
    CHECK(!strcmp(hx, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"), "sha256(2 blocks)=%s", hx);

    // Genesis block
    uint8_t g[80];
    make_header(g, 1, NULL, "4a5e1e4baab89f3a32518a88c31bc87f618f76673e2cc77ab2127b7afdeda33b", 1231006505, 0x1d00ffff, 2083236893);
    sha256d(g, 80, out); disp_hash(out, hx);
    CHECK(!strcmp(hx, "000000000019d6689c085ae165831e934ff763ae46a2a6c172b3f1b60a8ce26f"), "genesis=%s", hx);
    double gd = hash_difficulty(out);
    CHECK(gd > 2536 && gd < 2537, "genesis difficulty %f", gd);
    CHECK(fabs(nbits_difficulty(0x1d00ffff) - 1.0) < 1e-9, "nbits diff 1");

    // Block 1 (non-zero previous hash)
    uint8_t b1[80];
    make_header(b1, 1, "000000000019d6689c085ae165831e934ff763ae46a2a6c172b3f1b60a8ce26f",
                "0e3e2357e806b6cdb1f70b54c3a3a17b6714ee1f0e68bebb44a74b1efd512098", 1231469665, 0x1d00ffff, 2573394689u);
    sha256d(b1, 80, out); disp_hash(out, hx);
    CHECK(!strcmp(hx, "00000000839a8e6886ab5951d76f411475428afc90947ee320161bbf18eb6048"), "block1=%s", hx);

    // Fast nonce path agrees with the reference on the real blocks
    sha_bake_t bk; uint8_t fh[32];
    sha256_bake(g, &bk);
    CHECK(sha256d_nonce(&bk, 2083236893, fh), "genesis nonce passes filter");
    sha256d(g, 80, out);
    CHECK(!memcmp(fh, out, 32), "genesis fast hash equal");
    sha256_bake(b1, &bk);
    CHECK(sha256d_nonce(&bk, 2573394689u, fh), "block1 nonce passes filter");
    sha256d(b1, 80, out);
    CHECK(!memcmp(fh, out, 32), "block1 fast hash equal");

    // Exhaustive agreement over many nonces of a random header
    uint8_t h[80]; srand(7);
    for (int i = 0; i < 80; i++) h[i] = rand();
    sha256_bake(h, &bk);
    int cand = 0, mism = 0;
    for (uint32_t n = 0; n < 3000000; n++) {
        put_le32(h + 76, n);
        bool fast = sha256d_nonce(&bk, n, fh);
        sha256d(h, 80, out);
        bool ref = out[31] == 0 && out[30] == 0;
        if (fast != ref || (fast && memcmp(fh, out, 32))) mism++;
        cand += ref;
    }
    CHECK(mism == 0, "fast path mismatches: %d", mism);
    CHECK(cand > 20 && cand < 90, "16-bit candidates in 3M nonces: %d", cand);
    printf("candidates over 3M nonces: %d (expected ~46)\n", cand);

    // Stratum header assembly against Python vectors
    if (argc > 1) {
        char *js = read_file(argv[1]);
        cJSON *arr = cJSON_Parse(js);
        int nv = cJSON_GetArraySize(arr), ok = 0;
        for (int i = 0; i < nv; i++) {
            cJSON *v = cJSON_GetArrayItem(arr, i);
            stratum_job_t *job = calloc(1, sizeof(*job));
            bool p = stratum_parse_notify(cJSON_GetObjectItem(v, "params"), job);
            CHECK(p, "parse vector %d", i);
            uint8_t en1[16], en2[16], hdr[80], want[80];
            int l1 = hex_to_bytes(cJSON_GetObjectItem(v, "en1")->valuestring, en1, 16);
            int l2 = hex_to_bytes(cJSON_GetObjectItem(v, "en2")->valuestring, en2, 16);
            hex_to_bytes(cJSON_GetObjectItem(v, "header")->valuestring, want, 80);
            stratum_build_header(job, en1, l1, en2, l2, hdr);
            bool same = !memcmp(hdr, want, 80);
            CHECK(same, "header vector %d", i);
            uint32_t nonce = (uint32_t)cJSON_GetObjectItem(v, "nonce")->valuedouble;
            put_le32(hdr + 76, nonce);
            sha256d(hdr, 80, out); bytes_to_hex(out, 32, hx);
            CHECK(!strcmp(hx, cJSON_GetObjectItem(v, "hash_with_nonce")->valuestring), "hash vector %d", i);
            CHECK(job->clean == (i % 2 == 0), "clean flag %d", i);
            ok += same;
            free(job);
        }
        printf("stratum vectors: %d/%d headers identical\n", ok, nv);
        cJSON_Delete(arr); free(js);
    }

    printf("%d checks, %d failures\n", checks, fails);
    return fails ? 1 : 0;
}
