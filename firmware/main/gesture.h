#pragma once
#include <stdint.h>
#include <stdbool.h>

// Turns raw touch samples into taps, multi-taps, long presses and drags.
// Pure logic so it can be tested on the computer.

typedef enum {
    G_DOWN,        // finger touched the glass
    G_TAPS,        // finished tap sequence: count = 1, 2 or 3
    G_LONG,        // held still for 2 s
    G_DRAG_START,  // x, y = where the finger went down
    G_DRAG,        // dx, dy = move since the start (pixels, right / down positive)
    G_DRAG_END,    // dx, dy = whole move; vy = finger speed at release (pixels per ms, down positive)
} gtype_t;

typedef struct {
    gtype_t type;
    int x, y, dx, dy, count;
    float vy;
} gevent_t;

typedef struct {
    bool down, dragging, long_sent;
    int x0, y0, lasty, lastx;
    uint32_t t0, tlast;
    float vy;
    int taps;
    uint32_t last_up;
} gesture_t;

#define GESTURE_TAP_GAP_MS 350
#define GESTURE_MAX_EVENTS 4

// Feed one sample (t in ms). Returns the number of events written to out.
int gesture_feed(gesture_t *g, uint32_t t, bool down, int x, int y, gevent_t *out);
