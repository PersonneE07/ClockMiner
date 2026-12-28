#include "gesture.h"
#include <stdlib.h>
#include <string.h>

#define MOVE_SLOP 9          // pixels before a press becomes a drag
#define TAP_MAX_MS 600
#define LONG_MS 2000

int gesture_feed(gesture_t *g, uint32_t t, bool down, int x, int y, gevent_t *out)
{
    int n = 0;
    if (down && !g->down) {
        g->down = true;
        g->dragging = g->long_sent = false;
        g->x0 = x; g->y0 = y; g->lasty = y; g->lastx = x;
        g->t0 = g->tlast = t;
        g->vy = 0;
        out[n++] = (gevent_t){ .type = G_DOWN, .x = x, .y = y };
    } else if (down && g->down) {
        if (!g->dragging && !g->long_sent && (abs(y - g->y0) > MOVE_SLOP || abs(x - g->x0) > MOVE_SLOP)) {
            g->dragging = true;
            g->taps = 0;
            out[n++] = (gevent_t){ .type = G_DRAG_START, .x = g->x0, .y = g->y0 };
        }
        uint32_t dt = t - g->tlast;
        if (dt > 0 && y != g->lasty) {
            float v = (float)(y - g->lasty) / (dt < 8 ? 8 : dt);
            g->vy = g->vy * 0.5f + v * 0.5f;
            g->lasty = y;
            g->tlast = t;
        }
        g->lastx = x;
        if (g->dragging) out[n++] = (gevent_t){ .type = G_DRAG, .x = x, .y = y, .dx = x - g->x0, .dy = y - g->y0 };
        else if (!g->long_sent && t - g->t0 >= LONG_MS) {
            g->long_sent = true;
            g->taps = 0;
            out[n++] = (gevent_t){ .type = G_LONG, .x = x, .y = y };
        }
    } else if (!down && g->down) {
        g->down = false;
        if (g->dragging) {
            float vy = (t - g->tlast > 80) ? 0 : g->vy;  // the finger had stopped
            out[n++] = (gevent_t){ .type = G_DRAG_END, .x = g->x0, .y = g->lasty, .dx = g->lastx - g->x0,
                                   .dy = g->lasty - g->y0, .vy = vy };
        } else if (!g->long_sent && t - g->t0 < TAP_MAX_MS) {
            g->taps++;
            g->last_up = t;
            if (g->taps >= 3) {
                out[n++] = (gevent_t){ .type = G_TAPS, .x = g->x0, .y = g->y0, .count = 3 };
                g->taps = 0;
            }
        }
    }
    if (!g->down && g->taps > 0 && t - g->last_up > GESTURE_TAP_GAP_MS) {
        out[n++] = (gevent_t){ .type = G_TAPS, .x = g->x0, .y = g->y0, .count = g->taps };
        g->taps = 0;
    }
    return n;
}
