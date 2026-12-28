#include "blockclock.h"

#ifdef ESP_PLATFORM
#include "freertos/FreeRTOS.h"
static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
#define LOCK() portENTER_CRITICAL(&mux)
#define UNLOCK() portEXIT_CRITICAL(&mux)
#else
#define LOCK()
#define UNLOCK()
#endif

static uint32_t height;      // latest known tip height
static int64_t block_us;     // monotonic time of that block, 0 if unknown
static uint32_t blocks;
static const char *source = "none";

uint32_t bc_height_from_coinb1(const uint8_t *cb, size_t len)
{
    // version(4) | 1 input | 32 zero bytes | ffffffff | script length | push n | height (n bytes, little endian)
    if (len < 46 || cb[4] != 1) return 0;
    for (int i = 5; i < 37; i++) if (cb[i]) return 0;
    for (int i = 37; i < 41; i++) if (cb[i] != 0xff) return 0;
    if (cb[41] >= 0xfd) return 0;
    int n = cb[42];
    if (n < 1 || n > 4 || 43 + n > (int)len) return 0;
    uint32_t h = 0;
    for (int i = n - 1; i >= 0; i--) h = h << 8 | cb[43 + i];
    return h;
}

static void bc_reset_u(void)
{
    height = 0;
    block_us = 0;
    blocks = 0;
    source = "none";
}
void bc_reset(void)
{
    LOCK();
    bc_reset_u();
    UNLOCK();

}

static void new_tip(uint32_t h, int64_t t_us, const char *src)
{
    if (height) blocks++;
    height = h;
    block_us = t_us;
    source = src;
}

static void bc_pool_tip_u(uint32_t h, int64_t now_us)
{
    if (!h || h < height) return;
    if (!height) {
        // first job after boot: the block is not new, its time comes from mempool.space
        height = h;
        source = "pool";
        return;
    }
    if (h > height) new_tip(h, now_us ? now_us : 1, "pool");
}
void bc_pool_tip(uint32_t h, int64_t now_us)
{
    LOCK();
    bc_pool_tip_u(h, now_us);
    UNLOCK();

}

static void bc_pool_new_block_u(int64_t now_us)
{
    new_tip(height ? height + 1 : 0, now_us ? now_us : 1, "pool");
    if (!height) blocks++;  // counted even before any height is known
}
void bc_pool_new_block(int64_t now_us)
{
    LOCK();
    bc_pool_new_block_u(now_us);
    UNLOCK();

}

static void bc_net_tip_u(uint32_t h, int64_t block_unix, int64_t now_unix, int64_t now_us)
{
    if (!h || h < height) return;
    int64_t age = now_unix - block_unix;
    if (age < 0) age = 0;               // block clocks can run a little ahead
    if (age > 7200) age = 7200;
    int64_t t = now_us - age * 1000000LL;
    if (t == 0) t = 1;
    if (h > height) new_tip(h, t, "mempool");   // the pool missed it (reconnecting, or no height)
    else if (!block_us) { block_us = t; source = "mempool"; }
}
void bc_net_tip(uint32_t h, int64_t block_unix, int64_t now_unix, int64_t now_us)
{
    LOCK();
    bc_net_tip_u(h, block_unix, now_unix, now_us);
    UNLOCK();

}

static int bc_age_s_u(int64_t now_us)
{
    if (!block_us) return -1;
    int64_t a = (now_us - block_us) / 1000000;
    return a < 0 ? 0 : a > 3600 ? 3600 : (int)a;
}
int bc_age_s(int64_t now_us)
{
    LOCK();
    int r = bc_age_s_u(now_us);
    UNLOCK();
    return r;

}

uint32_t bc_blocks(void) { return blocks; }
uint32_t bc_height(void) { return height; }
const char *bc_source(void) { return source; }
