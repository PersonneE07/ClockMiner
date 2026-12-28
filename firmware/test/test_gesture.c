// Host tests for the touch gestures.
#include <stdio.h>
#include <string.h>
#include "gesture.h"

static int fails, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

typedef struct { int taps1, taps2, taps3, longs, drag_starts, drag_ends; int last_dy, last_dx; float last_vy; int start_x; } tally_t;

static void run(gesture_t *g, uint32_t *t, bool down, int x, int y, int ms, tally_t *k)
{
    // sample every 20 ms like the firmware loop
    for (int e = 0; e < ms; e += 20) {
        gevent_t ev[GESTURE_MAX_EVENTS];
        int n = gesture_feed(g, *t, down, x, y, ev);
        for (int i = 0; i < n; i++) {
            switch (ev[i].type) {
            case G_TAPS: if (ev[i].count == 1) k->taps1++; else if (ev[i].count == 2) k->taps2++; else k->taps3++; break;
            case G_LONG: k->longs++; break;
            case G_DRAG_START: k->drag_starts++; k->start_x = ev[i].x; break;
            case G_DRAG: k->last_dy = ev[i].dy; break;
            case G_DRAG_END: k->drag_ends++; k->last_dy = ev[i].dy; k->last_dx = ev[i].dx; k->last_vy = ev[i].vy; break;
            default: break;
            }
        }
        *t += 20;
    }
}

int main(void)
{
    gesture_t g; tally_t k; uint32_t t;

    memset(&g, 0, sizeof g); memset(&k, 0, sizeof k); t = 1000;
    run(&g, &t, true, 120, 120, 100, &k); run(&g, &t, false, 0, 0, 500, &k);
    CHECK(k.taps1 == 1 && !k.taps3 && !k.drag_starts, "single tap: %d %d", k.taps1, k.taps3);

    memset(&g, 0, sizeof g); memset(&k, 0, sizeof k); t = 1000;
    for (int i = 0; i < 3; i++) { run(&g, &t, true, 120, 120, 80, &k); run(&g, &t, false, 0, 0, 120, &k); }
    run(&g, &t, false, 0, 0, 500, &k);
    CHECK(k.taps3 == 1 && k.taps1 == 0 && k.taps2 == 0, "triple tap: 1=%d 2=%d 3=%d", k.taps1, k.taps2, k.taps3);

    memset(&g, 0, sizeof g); memset(&k, 0, sizeof k); t = 1000;
    for (int i = 0; i < 2; i++) { run(&g, &t, true, 120, 120, 80, &k); run(&g, &t, false, 0, 0, 120, &k); }
    run(&g, &t, false, 0, 0, 500, &k);
    CHECK(k.taps2 == 1 && !k.taps3, "double tap reported once as 2");

    memset(&g, 0, sizeof g); memset(&k, 0, sizeof k); t = 1000;
    run(&g, &t, true, 120, 120, 2600, &k); run(&g, &t, false, 0, 0, 500, &k);
    CHECK(k.longs == 1 && k.taps1 == 0, "long press: longs=%d taps=%d", k.longs, k.taps1);

    // slow drag up by 60 px on the left half, finger stops before release
    memset(&g, 0, sizeof g); memset(&k, 0, sizeof k); t = 1000;
    run(&g, &t, true, 70, 140, 40, &k);
    for (int y = 140; y >= 80; y -= 5) run(&g, &t, true, 70, y, 20, &k);
    run(&g, &t, true, 70, 80, 200, &k);
    run(&g, &t, false, 0, 0, 40, &k);
    CHECK(k.drag_starts == 1 && k.drag_ends == 1 && k.start_x == 70, "drag events");
    CHECK(k.last_dy == -60, "drag distance %d", k.last_dy);
    CHECK(k.last_vy == 0, "stopped finger has no fling: %f", k.last_vy);
    CHECK(k.taps1 == 0, "a drag is not a tap");

    // quick flick down
    memset(&g, 0, sizeof g); memset(&k, 0, sizeof k); t = 1000;
    run(&g, &t, true, 170, 100, 20, &k);
    for (int y = 100; y <= 180; y += 20) run(&g, &t, true, 170, y, 20, &k);
    run(&g, &t, false, 0, 0, 40, &k);
    CHECK(k.last_vy > 0.5f, "flick speed %f px/ms", k.last_vy);

    // swipe from right to left
    memset(&g, 0, sizeof g); memset(&k, 0, sizeof k); t = 1000;
    run(&g, &t, true, 190, 120, 20, &k);
    for (int x = 190; x >= 60; x -= 26) run(&g, &t, true, x, 124, 20, &k);
    run(&g, &t, false, 0, 0, 40, &k);
    CHECK(k.drag_ends == 1 && k.last_dx <= -120 && k.last_dy < 10 && k.taps1 == 0, "swipe left dx=%d dy=%d", k.last_dx, k.last_dy);
    printf("%d checks, %d failures\n", checks, fails);
    return fails ? 1 : 0;
}
