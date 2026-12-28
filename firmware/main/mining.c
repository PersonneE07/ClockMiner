// Mining workers: hardware SHA-256 on core 1, software SHA-256 on core 0.
#include "mining.h"
#include "sha256_sw.h"
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "freertos/queue.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_attr.h"
#include "esp_timer.h"
#include "soc/soc.h"
#include "soc/hwcrypto_reg.h"
#include "hal/sha_types.h"
#include "sha/sha_core.h"
#include "esp_rom_sys.h"
#include "xtensa/xtruntime.h"
#include "xtensa/config/core.h"

static const char *TAG = "mining";

#define HW_BATCH 8192
#define SW_BATCH 8192

mining_stats_t g_mining;

typedef struct {
    uint32_t gen;
    uint8_t header[80] __attribute__((aligned(4)));
    char job_id[64];
    char en2_hex[17];
    uint32_t ntime;
    double pool_diff, net_diff;
} work_t;

static SemaphoreHandle_t lock;
static QueueHandle_t share_q;
static stratum_job_t job;
static uint8_t en1[16];
static size_t en1_len;
static int en2_size = 4;
static uint64_t en2_counter;
static work_t cur;
static uint64_t next_nonce;
static bool valid;
static volatile uint32_t cur_gen;
static volatile double pool_diff = 0.0003;
static volatile uint32_t hw_hashes, sw_hashes0, sw_hashes1;

static void rebuild_locked(void)
{
    uint8_t en2[8] = { 0 };
    for (int i = 0; i < en2_size; i++) en2[i] = (uint8_t)(en2_counter >> (8 * i));
    bytes_to_hex(en2, en2_size, cur.en2_hex);
    stratum_build_header(&job, en1, en1_len, en2, en2_size, cur.header);
    strcpy(cur.job_id, job.job_id);
    cur.ntime = job.ntime;
    cur.pool_diff = pool_diff;
    cur.net_diff = nbits_difficulty(job.nbits);
    next_nonce = 0;
    cur.gen = ++cur_gen;
}

void mining_set_job(const stratum_job_t *j, const uint8_t *e1, size_t e1_len, int e2_size)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    memcpy(&job, j, sizeof(job));
    en1_len = e1_len > sizeof(en1) ? sizeof(en1) : e1_len;
    memcpy(en1, e1, en1_len);
    en2_size = e2_size < 1 ? 1 : e2_size > 8 ? 8 : e2_size;
    en2_counter = ((uint64_t)esp_random() << 32 | esp_random());
    if (en2_size < 8) en2_counter &= (1ULL << (8 * en2_size)) - 1;
    valid = true;
    rebuild_locked();
    xSemaphoreGive(lock);
}

void mining_set_difficulty(double d)
{
    if (d > 0) pool_diff = d;
}

double mining_difficulty(void) { return pool_diff; }

void mining_pause(void)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    valid = false;
    cur_gen++;
    xSemaphoreGive(lock);
    xQueueReset(share_q);  // shares of the old session would only be rejected
}

bool mining_next_share(share_t *out)
{
    return xQueueReceive(share_q, out, 0) == pdTRUE;
}

// Hands out the next range of nonces of the current work.
static volatile bool hold;
static volatile bool hw_busy;
bool mining_held(void) { return hold; }  // the hardware task is inside a batch (SHA registers in use)

// While on, no new batch starts; returns once the hardware batch in progress has
// finished, so flash writing (firmware update) never overlaps the SHA registers.
void mining_hold(bool on)
{
    if (!lock) { hold = on; return; }  // before mining_init
    xSemaphoreTake(lock, portMAX_DELAY);
    hold = on;
    xSemaphoreGive(lock);
    for (int i = 0; on && hw_busy && i < 100; i++) vTaskDelay(pdMS_TO_TICKS(5));
}

static bool get_batch(work_t *w, uint32_t count, uint32_t *start, volatile bool *busy)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    if (!valid || hold) {
        xSemaphoreGive(lock);
        return false;
    }
    if (next_nonce + count > 0x100000000ULL) {
        en2_counter++;
        if (en2_size < 8) en2_counter &= (1ULL << (8 * en2_size)) - 1;
        rebuild_locked();
    }
    if (w->gen != cur.gen) memcpy(w, &cur, sizeof(cur));
    *start = (uint32_t)next_nonce;
    next_nonce += count;
    if (busy) *busy = true;
    xSemaphoreGive(lock);
    return true;
}

static void handle_hash(const work_t *w, uint32_t nonce, const uint8_t hash[32])
{
    __atomic_fetch_add(&g_mining.candidates, 1, __ATOMIC_RELAXED);
    double d = hash_difficulty(hash);
    // written by the hardware task and the software tasks: under a lock
    static portMUX_TYPE best_mux = portMUX_INITIALIZER_UNLOCKED;
    portENTER_CRITICAL(&best_mux);
    if (d > g_mining.best_diff) g_mining.best_diff = d;
    portEXIT_CRITICAL(&best_mux);
    if (d >= MINING_NICE_DIFF) __atomic_fetch_add(&g_mining.nice_found, 1, __ATOMIC_RELAXED);
    if (d < w->pool_diff) return;
    share_t s;
    strcpy(s.job_id, w->job_id);
    strcpy(s.en2_hex, w->en2_hex);
    s.ntime = w->ntime;
    s.nonce = nonce;
    s.diff = d;
    __atomic_fetch_add(&g_mining.shares_found, 1, __ATOMIC_RELAXED);
    if (d >= w->net_diff) {
        __atomic_fetch_add(&g_mining.blocks_found, 1, __ATOMIC_RELAXED);
        ESP_LOGW(TAG, "BLOCK! diff %.1f", d);
    }
    if (xQueueSend(share_q, &s, 0) != pdTRUE) ESP_LOGW(TAG, "share queue full");
}

// ---------------------------------------------------------------- hardware

static inline void IRAM_ATTR hw_wait(void)
{
    while (REG_READ(SHA_BUSY_REG)) {
    }
}

static void IRAM_ATTR hw_midstate(const uint8_t *hdr, uint32_t mid[8])
{
    volatile uint32_t *M = (volatile uint32_t *)SHA_TEXT_BASE;
    volatile uint32_t *H = (volatile uint32_t *)SHA_H_BASE;
    const uint32_t *in = (const uint32_t *)hdr;
    REG_WRITE(SHA_MODE_REG, SHA2_256);
    for (int i = 0; i < 16; i++) M[i] = in[i];
    REG_WRITE(SHA_START_REG, 1);
    hw_wait();
    for (int i = 0; i < 8; i++) mid[i] = H[i];
}

// Words 9..14 of both message blocks are always zero. In fast mode they are
// written once per batch instead of twice per nonce (the message registers
// keep their value between operations); this saves 12 of 40 register writes
// for every nonce. A boot self-test and a software re-check of every result
// guard this, and the full version is used if anything disagrees.
static inline void IRAM_ATTR hw_zero_words(void)
{
    volatile uint32_t *M = (volatile uint32_t *)SHA_TEXT_BASE;
    for (int i = 9; i < 15; i++) M[i] = 0;
}

static inline void IRAM_ATTR hw_one(const uint32_t mid[8], uint32_t t0, uint32_t t1, uint32_t t2,
                                    uint32_t nonce, bool fast)
{
    volatile uint32_t *M = (volatile uint32_t *)SHA_TEXT_BASE;
    volatile uint32_t *H = (volatile uint32_t *)SHA_H_BASE;
    H[0] = mid[0]; H[1] = mid[1]; H[2] = mid[2]; H[3] = mid[3];
    H[4] = mid[4]; H[5] = mid[5]; H[6] = mid[6]; H[7] = mid[7];
    M[0] = t0; M[1] = t1; M[2] = t2; M[3] = nonce;
    M[4] = 0x00000080; M[5] = 0; M[6] = 0; M[7] = 0; M[8] = 0;
    if (!fast) { M[9] = 0; M[10] = 0; M[11] = 0; M[12] = 0; M[13] = 0; M[14] = 0; }
    M[15] = 0x80020000;
    REG_WRITE(SHA_CONTINUE_REG, 1);
    hw_wait();
    M[0] = H[0]; M[1] = H[1]; M[2] = H[2]; M[3] = H[3];
    M[4] = H[4]; M[5] = H[5]; M[6] = H[6]; M[7] = H[7];
    M[8] = 0x00000080;
    if (!fast) { M[9] = 0; M[10] = 0; M[11] = 0; M[12] = 0; M[13] = 0; M[14] = 0; }
    M[15] = 0x00010000;
    REG_WRITE(SHA_START_REG, 1);
    hw_wait();
}

static inline void IRAM_ATTR hw_read(uint8_t hash[32])
{
    volatile uint32_t *H = (volatile uint32_t *)SHA_H_BASE;
    uint32_t *o = (uint32_t *)hash;
    for (int i = 0; i < 8; i++) o[i] = H[i];
}

typedef struct { uint32_t nonce; uint8_t hash[32] __attribute__((aligned(4))); } cand_t;

static uint32_t IRAM_ATTR hw_batch(const work_t *w, const uint32_t mid[8], uint32_t start, uint32_t count,
                                   bool fast, cand_t *cands, int *ncand, int maxc)
{
    const uint32_t *t = (const uint32_t *)(w->header + 64);
    uint32_t t0 = t[0], t1 = t[1], t2 = t[2];
    volatile uint32_t *H = (volatile uint32_t *)SHA_H_BASE;
    REG_WRITE(SHA_MODE_REG, SHA2_256);
    hw_zero_words();
    uint32_t n = start, end = start + count;
    while (n != end) {
        hw_one(mid, t0, t1, t2, n, fast);
        if ((H[7] >> 16) == 0 && *ncand < maxc) {
            cands[*ncand].nonce = n;
            hw_read(cands[*ncand].hash);
            (*ncand)++;
        }
        n++;
        if ((n & 0xff) == 0 && cur_gen != w->gen) break;
    }
    return n - start;
}

// Pipelined loop: the SHA engine takes in its 16 message words when a block
// starts, so the words of the next block are written while the current one is
// computed (the same idea as the AxeHub fork of NerdMiner). Only the midstate
// and the first hash are copied between blocks. With record_all, the digest of
// every nonce is kept (self-test).
static uint32_t IRAM_ATTR hw_batch_pipe(const work_t *w, const uint32_t mid[8], uint32_t start, uint32_t count,
                                        cand_t *cands, int *ncand, int maxc, bool record_all)
{
    const uint32_t *t = (const uint32_t *)(w->header + 64);
    const uint32_t t0 = t[0], t1 = t[1], t2 = t[2];
    volatile uint32_t *M = (volatile uint32_t *)SHA_TEXT_BASE;
    volatile uint32_t *H = (volatile uint32_t *)SHA_H_BASE;
    REG_WRITE(SHA_MODE_REG, SHA2_256);
    hw_zero_words();
    uint32_t n = start, end = start + count;
    if (n == end) return 0;
    H[0] = mid[0]; H[1] = mid[1]; H[2] = mid[2]; H[3] = mid[3];
    H[4] = mid[4]; H[5] = mid[5]; H[6] = mid[6]; H[7] = mid[7];
    M[0] = t0; M[1] = t1; M[2] = t2; M[3] = n;
    M[4] = 0x00000080; M[5] = 0; M[6] = 0; M[7] = 0; M[8] = 0;
    M[15] = 0x80020000;
    REG_WRITE(SHA_CONTINUE_REG, 1);
    for (;;) {
        // while block 2 of nonce n runs: padding of the second hash
        M[8] = 0x00000080;
        M[15] = 0x00010000;
        hw_wait();
        uint32_t h0 = H[0], h1 = H[1], h2 = H[2], h3 = H[3];
        M[0] = h0; M[1] = h1; M[2] = h2; M[3] = h3;
        uint32_t h4 = H[4], h5 = H[5], h6 = H[6], h7 = H[7];
        M[4] = h4; M[5] = h5; M[6] = h6; M[7] = h7;
        REG_WRITE(SHA_START_REG, 1);
        // while the second hash of nonce n runs: block 2 of nonce n + 1
        uint32_t nn = n + 1;
        M[0] = t0; M[1] = t1; M[2] = t2; M[3] = nn;
        M[4] = 0x00000080; M[5] = 0; M[6] = 0; M[7] = 0; M[8] = 0;
        M[15] = 0x80020000;
        hw_wait();
        if ((record_all || (H[7] >> 16) == 0) && *ncand < maxc) {
            cands[*ncand].nonce = n;
            hw_read(cands[*ncand].hash);
            (*ncand)++;
        }
        n = nn;
        if (n == end) break;
        if ((n & 0xff) == 0 && cur_gen != w->gen) break;
        H[0] = mid[0]; H[1] = mid[1]; H[2] = mid[2]; H[3] = mid[3];
        H[4] = mid[4]; H[5] = mid[5]; H[6] = mid[6]; H[7] = mid[7];
        REG_WRITE(SHA_CONTINUE_REG, 1);
    }
    return n - start;
}

// Header of the genesis block: every self-test mines it, nonce 2083236893 is the real one.
#define GENESIS_NONCE 2083236893u
static const uint8_t GENESIS[80] = {
    0x01, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0x3b, 0xa3, 0xed, 0xfd, 0x7a, 0x7b, 0x12, 0xb2, 0x7a, 0xc7, 0x2c, 0x3e, 0x67, 0x76, 0x8f, 0x61,
    0x7f, 0xc8, 0x1b, 0xc3, 0x88, 0x8a, 0x51, 0x32, 0x3a, 0x9f, 0xb8, 0xaa, 0x4b, 0x1e, 0x5e, 0x4a,
    0x29, 0xab, 0x5f, 0x49, 0xff, 0xff, 0x00, 0x1d, 0x1d, 0xac, 0x2b, 0x7c,
};

// Same pipeline in assembly (sha_hw_s3.S). It stops at each candidate, so it is
// called again from the next nonce; ranges of 1024 nonces keep the job check.
typedef struct { uint32_t sha, text, h, t15_block2, t15_second; } sha_hw_ctx_t;
extern uint32_t sha_hw_s3_mine(const sha_hw_ctx_t *ctx, const uint32_t *mid, const uint32_t *blk,
                               uint32_t *nonce_io, uint32_t nonce_end, uint32_t *out_hash);
static const DRAM_ATTR sha_hw_ctx_t hw_ctx = { DR_REG_SHA_BASE, SHA_TEXT_BASE, SHA_H_BASE, 0x80020000, 0x00010000 };

// With quiet set, interrupts of this core are masked during each 4096-nonce
// range (about 12 ms); the inter-core stall used by flash writes is above that
// level and still gets through.
static bool hw_quiet;
static uint32_t IRAM_ATTR hw_batch_asm(const work_t *w, const uint32_t mid[8], uint32_t start, uint32_t count,
                                       cand_t *cands, int *ncand, int maxc)
{
    const uint32_t *t = (const uint32_t *)(w->header + 64);
    uint32_t n = start, end = start + count;
    uint32_t h[8] __attribute__((aligned(4)));
    while (n != end) {
        uint32_t chunk_end = end - n > 4096 ? n + 4096 : end;
        uint32_t nn = n;
        bool quiet = hw_quiet;
        uint32_t irq = 0;
        if (quiet) irq = XTOS_SET_INTLEVEL(XCHAL_EXCM_LEVEL);
        while (sha_hw_s3_mine(&hw_ctx, mid, t, &nn, chunk_end, h)) {
            if (*ncand < maxc) {
                cands[*ncand].nonce = nn;
                memcpy(cands[*ncand].hash, h, 32);
                (*ncand)++;
            }
            if (++nn == chunk_end) break;
        }
        if (quiet) XTOS_RESTORE_INTLEVEL(irq);
        n = chunk_end;
        if (cur_gen != w->gen) break;
    }
    return n - start;
}

// The assembly loop finds exactly the candidates of the checked C pipeline over
// 600 000 nonces around the genesis nonce, each one equal to the software digest.
static bool hw_selftest_asm(void)
{
    work_t *w = calloc(1, sizeof(work_t));
    cand_t *a = calloc(32, sizeof(cand_t)), *b = calloc(32, sizeof(cand_t));
    bool ok = w && a && b;
    if (ok) {
        memcpy(w->header, GENESIS, 80);
        w->gen = cur_gen;
        uint32_t mid[8];
        int na = 0, nb = 0;
        const uint32_t first = GENESIS_NONCE - 300000;
        uint32_t da = 0, db = 0;
        esp_sha_acquire_hardware();
        hw_midstate(w->header, mid);
        esp_sha_release_hardware();
        // in slices, so the crypto lock (shared with Wi-Fi) is never held long
        for (uint32_t k = 0; k < 600000; k += 25000) {
            esp_sha_acquire_hardware();
            da += hw_batch_asm(w, mid, first + k, 25000, a, &na, 32);
            db += hw_batch_pipe(w, mid, first + k, 25000, b, &nb, 32, false);
            esp_sha_release_hardware();
            vTaskDelay(1);
        }
        ok = da == 600000 && db == 600000 && na == nb && na > 0;
        bool found = false;
        uint8_t ref[32];
        for (int i = 0; ok && i < na; i++) {
            if (a[i].nonce != b[i].nonce || memcmp(a[i].hash, b[i].hash, 32)) ok = false;
            memcpy(w->header + 76, &a[i].nonce, 4);
            sha256d(w->header, 80, ref);
            if (memcmp(ref, a[i].hash, 32)) ok = false;
            if (a[i].nonce == GENESIS_NONCE) found = true;
        }
        ok = ok && found;
        ESP_LOGI(TAG, "assembly loop: %d candidates compared, %s", na, ok ? "identical" : "DIFFERENT");
    }
    free(w); free(a); free(b);
    return ok;
}

// kH/s of one hardware loop over about 0.3 s, before the mining tasks start
static float hw_bench(int mode)
{
    work_t *w = calloc(1, sizeof(work_t));
    if (!w) return 0;
    w->gen = cur_gen;
    for (int i = 0; i < 80; i++) w->header[i] = (uint8_t)(i * 37 + 11);
    uint32_t mid[8];
    cand_t c[8];
    uint32_t total = 0, n = 0;
    esp_sha_acquire_hardware();
    hw_midstate(w->header, mid);
    esp_sha_release_hardware();
    int64_t t0 = esp_timer_get_time(), t1 = t0, held = 0;
    while (t1 - t0 < 300000) {
        int nc = 0;
        int64_t b0 = esp_timer_get_time();
        esp_sha_acquire_hardware();
        hw_quiet = mode == 4;
        total += mode >= 3 ? hw_batch_asm(w, mid, n, HW_BATCH, c, &nc, 8)
               : mode == 2 ? hw_batch_pipe(w, mid, n, HW_BATCH, c, &nc, 8, false)
                           : hw_batch(w, mid, n, HW_BATCH, true, c, &nc, 8);
        esp_sha_release_hardware();
        t1 = esp_timer_get_time();
        held += t1 - b0;
        n += HW_BATCH;
        vTaskDelay(1);
    }
    hw_quiet = false;
    free(w);
    return total / (held / 1e6f) / 1000.0f;  // speed while computing, pauses left out
}

// The pipelined loop gives exactly the software digests: 400 consecutive nonces
// compared in full, then the real genesis nonce found by the filter.
static bool hw_selftest_pipe(void)
{
    const int N_ALL = 400;
    work_t *w = calloc(1, sizeof(work_t));
    cand_t *c = calloc(N_ALL, sizeof(cand_t));
    if (!w || !c) { free(w); free(c); return false; }
    memcpy(w->header, GENESIS, 80);
    w->gen = cur_gen;
    uint32_t mid[8];
    uint8_t sw_hash[32];
    esp_sha_acquire_hardware();
    hw_midstate(w->header, mid);
    int nc = 0;
    const uint32_t first = GENESIS_NONCE - 200;
    uint32_t done = hw_batch_pipe(w, mid, first, N_ALL, c, &nc, N_ALL, true);
    bool ok = done == (uint32_t)N_ALL && nc == N_ALL;
    for (int i = 0; ok && i < N_ALL; i++) {
        uint32_t n = first + i;
        memcpy(w->header + 76, &n, 4);
        sha256d(w->header, 80, sw_hash);
        if (c[i].nonce != n || memcmp(c[i].hash, sw_hash, 32)) ok = false;
    }
    if (ok) {
        nc = 0;
        hw_batch_pipe(w, mid, GENESIS_NONCE - 5000, 10000, c, &nc, 8, false);
        bool found = false;
        for (int i = 0; i < nc; i++) if (c[i].nonce == GENESIS_NONCE) found = true;
        ok = found;
    }
    esp_sha_release_hardware();
    free(w);
    free(c);
    return ok;
}

// Compares every hardware result with the software reference.
static bool hw_selftest(bool fast)
{
    work_t *w = calloc(1, sizeof(work_t));
    if (!w) return false;
    memcpy(w->header, GENESIS, 80);
    w->gen = cur_gen;
    uint32_t mid[8];
    uint8_t hw_hash[32] __attribute__((aligned(4))), sw_hash[32];
    bool ok = true;
    esp_sha_acquire_hardware();
    hw_midstate(w->header, mid);
    const uint32_t *t = (const uint32_t *)(w->header + 64);
    REG_WRITE(SHA_MODE_REG, SHA2_256);
    hw_zero_words();
    // 1) every nonce of a short run, full digest compared
    for (uint32_t i = 0; i < 300 && ok; i++) {
        uint32_t n = GENESIS_NONCE - 150 + i;
        hw_one(mid, t[0], t[1], t[2], n, fast);
        hw_read(hw_hash);
        memcpy(w->header + 76, &n, 4);
        sha256d(w->header, 80, sw_hash);
        if (memcmp(hw_hash, sw_hash, 32)) ok = false;
    }
    // 2) the batch loop finds the real genesis nonce
    if (ok) {
        cand_t c[8];
        int nc = 0;
        hw_batch(w, mid, GENESIS_NONCE - 5000, 10000, fast, c, &nc, 8);
        bool found = false;
        for (int i = 0; i < nc; i++) {
            uint32_t n = c[i].nonce;
            memcpy(w->header + 76, &n, 4);
            sha256d(w->header, 80, sw_hash);
            if (memcmp(c[i].hash, sw_hash, 32)) ok = false;
            if (n == GENESIS_NONCE) found = true;
        }
        if (!found) ok = false;
    }
    esp_sha_release_hardware();
    free(w);
    return ok;
}

static void hw_task(void *arg)
{
    work_t *w = calloc(1, sizeof(work_t));
    uint8_t *check = malloc(80);
    cand_t cands[8];
    uint32_t mid[8], mid_gen = 0;
    bool fast = g_mining.hw_fast, pipe = g_mining.hw_pipe, asm_loop = g_mining.hw_asm;
    uint32_t batches = 0;
    for (;;) {
        uint32_t start;
        if (!get_batch(w, HW_BATCH, &start, &hw_busy)) {
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }
        // The crypto lock is shared with hardware AES (TLS, Wi-Fi), so it is
        // held for one batch only (about 25 ms) and then offered to others.
        esp_sha_acquire_hardware();
        if (mid_gen != w->gen) {
            hw_midstate(w->header, mid);
            mid_gen = w->gen;
        }
        int nc = 0;
        uint32_t done = asm_loop ? hw_batch_asm(w, mid, start, HW_BATCH, cands, &nc, 8)
                      : pipe ? hw_batch_pipe(w, mid, start, HW_BATCH, cands, &nc, 8, false)
                             : hw_batch(w, mid, start, HW_BATCH, fast, cands, &nc, 8);
        esp_sha_release_hardware();
        hw_hashes += done;
        for (int i = 0; i < nc; i++) {
            uint8_t ref[32];
            memcpy(check, w->header, 76);
            memcpy(check + 76, &cands[i].nonce, 4);
            sha256d(check, 80, ref);
            if (memcmp(ref, cands[i].hash, 32)) {
                g_mining.hw_errors++;
                if (asm_loop) {
                    asm_loop = false;
                    g_mining.hw_asm = false;
                    g_mining.hw_quiet = hw_quiet = false;
                    ESP_LOGW(TAG, "hardware result mismatch, leaving the assembly loop");
                } else if (pipe) {
                    pipe = false;
                    g_mining.hw_pipe = false;
                    ESP_LOGW(TAG, "hardware result mismatch, leaving the pipelined loop");
                } else if (fast) {
                    fast = false;
                    g_mining.hw_fast = false;
                    ESP_LOGW(TAG, "hardware result mismatch, using full register writes");
                }
                continue;
            }
            handle_hash(w, cands[i].nonce, ref);
        }
        hw_busy = false;
        esp_rom_delay_us(20);  // let a waiting task take the lock
        if (++batches % 64 == 0) vTaskDelay(1);
    }
}

// ---------------------------------------------------------------- software

static void sw_task(void *arg)
{
    volatile uint32_t *counter = (volatile uint32_t *)arg;
    work_t *w = calloc(1, sizeof(work_t));
    sha_bake_t bk;
    uint32_t bake_gen = 0;
    uint8_t hash[32];
    for (;;) {
        uint32_t start;
        if (!get_batch(w, SW_BATCH, &start, NULL)) {
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }
        if (bake_gen != w->gen) {
            sha256_bake(w->header, &bk);
            bake_gen = w->gen;
        }
        uint32_t n = start, end = start + SW_BATCH;
        while (n != end) {
            if (sha256d_nonce(&bk, n, hash)) handle_hash(w, n, hash);
            n++;
            if ((n & 0xff) == 0 && cur_gen != w->gen) break;
        }
        *counter += n - start;
        vTaskDelay(1);
    }
}

uint32_t mining_hash_counter(void) { return hw_hashes + sw_hashes0 + sw_hashes1; }
uint32_t mining_hw_counter(void) { return hw_hashes; }
uint32_t mining_sw_counter(void) { return sw_hashes0 + sw_hashes1; }

void mining_init(void)
{
    lock = xSemaphoreCreateMutex();
    share_q = xQueueCreate(16, sizeof(share_t));
    memset(&g_mining, 0, sizeof(g_mining));
}

// Self-tests and speed measurements run on core 1, where the hardware loop
// will run, before the mining tasks start.
static SemaphoreHandle_t setup_done;
static bool setup_full_ok;

static void setup_task(void *arg)
{
    bool fast_ok = hw_selftest(true);
    bool full_ok = fast_ok || hw_selftest(false);
    g_mining.hw_ok = full_ok;
    g_mining.hw_fast = fast_ok;
    g_mining.hw_pipe = fast_ok && hw_selftest_pipe();
    bool asm_ok = g_mining.hw_pipe && hw_selftest_asm();
    ESP_LOGI(TAG, "SHA self-test: assembly %s, pipelined %s, fast %s, full %s", asm_ok ? "ok" : "FAIL",
             g_mining.hw_pipe ? "ok" : "FAIL", fast_ok ? "ok" : "FAIL", full_ok ? "ok" : "FAIL");
    // measure each loop that passed, keep the fastest
    if (fast_ok) g_mining.bench_fast = hw_bench(1);
    if (g_mining.hw_pipe) g_mining.bench_pipe = hw_bench(2);
    if (asm_ok) {
        g_mining.bench_asm = hw_bench(3);
        g_mining.bench_quiet = hw_bench(4);
    }
    int best = 1;
    float top = g_mining.bench_fast;
    if (g_mining.hw_pipe && g_mining.bench_pipe > top) { best = 2; top = g_mining.bench_pipe; }
    if (asm_ok && g_mining.bench_asm > top) { best = 3; top = g_mining.bench_asm; }
    if (asm_ok && g_mining.bench_quiet > top) { best = 4; top = g_mining.bench_quiet; }
    g_mining.hw_asm = best >= 3;
    g_mining.hw_quiet = hw_quiet = best == 4;
    if (best == 1) g_mining.hw_pipe = false;  // the pipeline stays as the fallback of the assembly loop
    ESP_LOGI(TAG, "SHA loops: fast %.1f, pipelined %.1f, assembly %.1f, quiet %.1f kH/s -> %s", g_mining.bench_fast,
             g_mining.bench_pipe, g_mining.bench_asm, g_mining.bench_quiet,
             best == 4 ? "assembly, quiet" : best == 3 ? "assembly" : best == 2 ? "pipelined" : "fast");
    setup_full_ok = full_ok;
    xSemaphoreGive(setup_done);
    vTaskDelete(NULL);
}

void mining_start_workers(void)
{
    setup_done = xSemaphoreCreateBinary();
    xTaskCreatePinnedToCore(setup_task, "mine_setup", 4096, NULL, 2, NULL, 1);
    xSemaphoreTake(setup_done, portMAX_DELAY);
    if (setup_full_ok) xTaskCreatePinnedToCore(hw_task, "mine_hw", 4096, NULL, 2, NULL, 1);
    else xTaskCreatePinnedToCore(sw_task, "mine_sw1", 4096, (void *)&sw_hashes1, 2, NULL, 1);
    xTaskCreatePinnedToCore(sw_task, "mine_sw0", 4096, (void *)&sw_hashes0, 1, NULL, 0);
}
