// The pile must follow the time since the last block, whatever the share rate.
#include <stdio.h>
#include <string.h>
#include "gfx.h"
#include "ui.h"

static uint16_t fb[GFX_W * GFX_H];
static int fails, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static void scenario(const char *name, int share_every_ms, int start_age)
{
    ui_init(7);
    ui_model_t m = { 0 };
    m.screen = SCR_MINING; m.time_ok = true; m.khs = 312; m.pool = 2; m.wifi_ok = true;
    int cap = ui_pile_capacity();
    printf("%s (capacity %d cells):", name, cap);
    uint32_t t = 1;
    for (int ms = 0; ms <= 13 * 60 * 1000; ms += 50, t += 50) {
        m.block_age_s = start_age + ms / 1000;
        if (ms == 11 * 60 * 1000) { m.blocks++; start_age = -(11 * 60); }  // a block arrives at minute 11
        if (ms % 217 < 50) m.candidates++;
        if (share_every_ms && ms % share_every_ms < 50) m.shares++;
        ui_render(&m, t);
        if (ms % 60000 == 0 && ms) {
            int min = ms / 60000;
            int age = m.block_age_s > 600 ? 600 : m.block_age_s;
            int want = cap * age / 600;
            printf(" %dmin:%d/%d", min, ui_pile_count(), want);
            int tol = cap / 12 + 3;  // falling cubes in flight and rounding
            CHECK(ui_pile_count() >= want - tol && ui_pile_count() <= want + tol,
                  "%s minute %d: pile %d, expected about %d", name, min, ui_pile_count(), want);
        }
    }
    printf("\n");
}

int main(void)
{
    gfx_bind(fb);
    scenario("4 shares per 16 s", 4000, 0);
    scenario("very few shares", 60000, 0);
    scenario("many shares", 1000, 0);
    scenario("boot 5 min after a block", 4000, 300);
    printf("%d checks, %d failures\n", checks, fails);
    return fails ? 1 : 0;
}
