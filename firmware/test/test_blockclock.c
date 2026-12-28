// Host test for the block clock: heights from real public-pool coinbase, and source merging.
#include <stdio.h>
#include <string.h>
#include "blockclock.h"
static int fails, checks;
#define CHECK(c) do { checks++; if (!(c)) { fails++; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)
static int hexb(const char *h, unsigned char *o) { int n = 0; while (h[0] && h[1]) { sscanf(h, "%2hhx", &o[n++]); h += 2; } return n; }
#define S 1000000LL
int main(void)
{
    unsigned char cb[200];
    // coinb1 sent by public-pool.io on 27 Dec 2026, job on top of block 981838
    int n = hexb("02000000010000000000000000000000000000000000000000000000000000000000000000ffffffff1b034ffb0e5075626c69632d506f6f6c", cb);
    CHECK(bc_height_from_coinb1(cb, n) == 981839);
    cb[5] = 1; CHECK(bc_height_from_coinb1(cb, n) == 0); cb[5] = 0;
    CHECK(bc_height_from_coinb1(cb, 20) == 0);

    // boot: pool first, mempool gives the time of the current block
    bc_reset();
    bc_pool_tip(981838, 1 * S);
    CHECK(bc_age_s(2 * S) == -1); CHECK(bc_blocks() == 0);
    bc_net_tip(981838, 1000000 - 300, 1000000, 10 * S);
    CHECK(bc_age_s(10 * S) == 300); CHECK(bc_blocks() == 0);
    CHECK(bc_age_s(70 * S) == 360);
    // a new block seen live by the pool
    bc_pool_tip(981839, 400 * S);
    CHECK(bc_blocks() == 1); CHECK(bc_age_s(400 * S) == 0); CHECK(bc_age_s(460 * S) == 60);
    CHECK(!strcmp(bc_source(), "pool"));
    // same block reported again by mempool later, with its own clock: no double count, time kept
    bc_net_tip(981839, 1000000 + 380, 1000000 + 500, 500 * S);
    CHECK(bc_blocks() == 1); CHECK(bc_age_s(500 * S) == 100);
    // pool was reconnecting and missed 981840: mempool catches it
    bc_net_tip(981840, 2000000 - 90, 2000000, 900 * S);
    CHECK(bc_blocks() == 2); CHECK(bc_age_s(900 * S) == 90); CHECK(!strcmp(bc_source(), "mempool"));
    // pool comes back on the same block: nothing changes
    bc_pool_tip(981840, 910 * S);
    CHECK(bc_blocks() == 2); CHECK(bc_age_s(910 * S) == 100);
    // stale or lower heights are ignored
    bc_pool_tip(981839, 920 * S); bc_net_tip(981838, 0, 2000000, 920 * S);
    CHECK(bc_blocks() == 2); CHECK(bc_height() == 981840);
    // block time ahead of our clock
    bc_net_tip(981841, 3000000 + 40, 3000000, 1200 * S);
    CHECK(bc_blocks() == 3); CHECK(bc_age_s(1200 * S) == 0);

    // boot: mempool first, then pool on the same block
    bc_reset();
    bc_net_tip(981838, 1000000 - 120, 1000000, 5 * S);
    bc_pool_tip(981838, 6 * S);
    CHECK(bc_blocks() == 0); CHECK(bc_age_s(6 * S) == 121);
    // pool without readable height
    bc_pool_new_block(50 * S);
    CHECK(bc_blocks() == 1); CHECK(bc_age_s(50 * S) == 0); CHECK(bc_height() == 981839);
    bc_net_tip(981839, 1000000, 1000045, 51 * S);
    CHECK(bc_blocks() == 1);
    // nothing known at all
    bc_reset(); CHECK(bc_age_s(5 * S) == -1);
    bc_pool_new_block(7 * S); CHECK(bc_blocks() == 1); CHECK(bc_age_s(8 * S) == 1);

    printf("%d checks, %d failures\n", checks, fails);
    return fails != 0;
}
