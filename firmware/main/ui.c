#include "ui.h"
#include "gfx.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

// language of the screen texts: 0 French, 1 English (set by main from the settings)
int ui_lang;
#define TR(fr, en) (ui_lang == 1 ? (en) : (fr))
#include <math.h>

// Palette from the design canvas
#define C_BG      0xffe1d0
#define C_INK     0x4a2328
#define C_HEAD    0xf4a07f
#define C_TRAIL   0xf7b598
#define C_SHARE_T 0xf0906c
#define C_DEEP    0xcf4f2a
#define C_MID     0xf0906c
#define C_LIGHT   0xf7ab8d
#define C_FLASH   0xfff6f0
#define C_NIGHT   0x9a5236

#define N 20
#define PITCH 12
#define CELL 11
#define MAX_DROPS 48
#define MAX_PILE 400
#define STEP_MS 50
#define PILE_TOP 2    // the pile fills the whole ball, up to above the time; texts get a halo

// The pile measures the time since the last network block: empty right after
// a block, full after 10 minutes (the average block time). Plain cubes keep it
// on schedule; cubes of shares found by the ball are orange.
#define C_FILL1 0xfbcab3
#define C_FILL2 0xf8bba0
#define BLOCK_S 600

enum { K_RAIN, K_SHARE, K_FILL };
typedef struct { int8_t c; float y, v; uint8_t len, blink, kind; uint32_t col; } drop_t;
typedef struct { int8_t c, r; uint32_t col; uint8_t flash; bool filler; } pile_t;

static int8_t top_row[N], bottom_row[N], top_free[N], lim[N];  // lim: highest row the pile may reach
static drop_t drops[MAX_DROPS];
static int ndrops;
static pile_t pile[MAX_PILE];
static int npile, capacity, target = -1, pending_fill;
static uint32_t seed = 9, last_cand, last_shares, last_blocks, last_step;
static bool primed;
static int sweep;  // steps left of the "new block" animation: blink, then the cubes fall away
#define SWEEP_STEPS 36
#define SWEEP_FALL 20

static float rnd(void)
{
    seed = (uint32_t)(((uint64_t)seed * 16807) % 2147483647);
    return seed / 2147483647.0f;
}

static bool inside(int c, int r)
{
    int x = c * PITCH + PITCH / 2 - 120, y = r * PITCH + PITCH / 2 - 120;
    return x * x + y * y < 123 * 123;
}

static int pick_col(void)
{
    int best = -1;
    for (int k = 0; k < 4; k++) {
        int c = (int)(rnd() * N) % N;
        if (top_free[c] >= lim[c] && (best < 0 || top_free[c] > top_free[best])) best = c;
    }
    if (best < 0)  // random tries failed: take any column with room
        for (int c = 0; c < N; c++)
            if (top_free[c] >= lim[c] && (best < 0 || top_free[c] > top_free[best])) best = c;
    return best < 0 ? N / 2 : best;
}

static uint32_t share_tone(void) { return rnd() > 0.8f ? C_DEEP : C_MID; }

static bool land(int c, uint32_t col, bool flash, bool filler)
{
    if (top_free[c] < lim[c] || npile >= MAX_PILE) return false;  // column full
    pile[npile++] = (pile_t){ c, top_free[c], col, flash ? 8 : 0, filler };
    top_free[c]--;
    return true;
}

static void spawn(int kind, float y)
{
    if (ndrops >= MAX_DROPS) return;
    int c = kind == K_RAIN ? (int)(rnd() * N) % N : pick_col();
    drop_t d = { .c = c, .kind = kind };
    d.y = y >= 0 ? y : (kind == K_SHARE ? top_row[c] + 1 : top_row[c] - 1);
    d.v = kind == K_SHARE ? 0.5f : kind == K_FILL ? 0.7f : 0.35f + rnd() * 0.45f;
    d.len = kind == K_SHARE ? 4 : kind == K_FILL ? 2 : 3 + (int)(rnd() * 5);
    d.blink = kind == K_SHARE ? 16 : 0;
    d.col = kind == K_SHARE ? share_tone() : kind == K_FILL ? (rnd() > 0.5f ? C_FILL1 : C_FILL2) : 0;
    drops[ndrops++] = d;
    if (kind == K_FILL) pending_fill++;
}

void ui_init(uint32_t s)
{
    seed = s ? s : 9;
    capacity = 0;
    for (int c = 0; c < N; c++) {
        int b = -1, t = 99;
        for (int r = 0; r < N; r++) if (inside(c, r)) { b = r; if (r < t) t = r; }
        bottom_row[c] = b; top_row[c] = t; top_free[c] = b;
        // two free rows under the edge of the ball, where share cubes appear and blink
        lim[c] = t + 2 > PILE_TOP ? t + 2 : PILE_TOP;
        if (b >= lim[c]) capacity += b - lim[c] + 1;
    }
    ndrops = npile = pending_fill = 0;
    target = -1;
    primed = false;
}

int ui_pile_count(void) { return npile; }
int ui_pile_target(void) { return target; }
int ui_pile_capacity(void) { return capacity; }

static void share_lands(const drop_t *d)
{
    if (target >= 0 && npile >= target + 2) {
        // ahead of schedule: the share colours the plain cube it lands on
        for (int i = npile - 1; i >= 0; i--) {
            if (pile[i].c == d->c && pile[i].r == top_free[d->c] + 1) {
                if (pile[i].filler) {
                    pile[i].col = d->col;
                    pile[i].filler = false;
                    pile[i].flash = 8;
                }
                return;  // otherwise it melts into the pile
            }
        }
        return;
    }
    land(d->c, d->col, true, false);
}

static void sim_step(void)
{
    for (int i = 0; i < npile; i++) if (pile[i].flash) pile[i].flash--;
    int k = 0;
    for (int i = 0; i < ndrops; i++) {
        drop_t d = drops[i];
        if (d.blink) { d.blink--; drops[k++] = d; continue; }
        d.y += d.v;
        int head = (int)floorf(d.y);
        if (d.kind == K_SHARE) {
            if (head >= top_free[d.c]) { share_lands(&d); continue; }
        } else if (d.kind == K_FILL) {
            if (head >= top_free[d.c]) {
                pending_fill--;
                land(d.c, d.col, false, true);
                continue;
            }
        } else if (head - d.len > top_free[d.c]) continue;
        drops[k++] = d;
    }
    ndrops = k;
    if (sweep) {
        if (--sweep == 0) {
            npile = 0;
            for (int c = 0; c < N; c++) top_free[c] = bottom_row[c];
        }
    }
}

static void consume_events(const ui_model_t *m)
{
    if (m->block_age_s >= 0) {
        int age = m->block_age_s > BLOCK_S ? BLOCK_S : m->block_age_s;
        target = (capacity * age + BLOCK_S / 2) / BLOCK_S;
    } else {
        target = -1;
    }
    if (!primed) {
        last_cand = m->candidates; last_shares = m->shares; last_blocks = m->blocks;
        primed = true;
        return;
    }
    uint32_t dc = m->candidates - last_cand, ds = m->shares - last_shares, db = m->blocks - last_blocks;
    last_cand = m->candidates; last_shares = m->shares; last_blocks = m->blocks;
    if (dc > 6) dc = 6;
    if (ds > 3) ds = 3;
    for (uint32_t i = 0; i < dc; i++) spawn(K_RAIN, -1);
    for (uint32_t i = 0; i < ds; i++) spawn(K_SHARE, -1);
    if (db && npile && !sweep) sweep = SWEEP_STEPS;
    // keep the pile on schedule with plain cubes, one per step at most
    if (target >= 0 && !sweep && npile + pending_fill < target) spawn(K_FILL, -1);
}

static void draw_pile(void)
{
    // new block: the whole pile blinks three times, then drops out of the ball
    bool blink = sweep > SWEEP_FALL && ((sweep / 3) % 2 == 0);
    int fall = 0;
    if (sweep && sweep <= SWEEP_FALL) {
        int k = SWEEP_FALL - sweep + 1;
        fall = k * k;
    }
    for (int i = 0; i < npile; i++) {
        color_t c = hex565(pile[i].col);
        if (pile[i].flash) c = gfx_mix(c, hex565(C_FLASH), pile[i].flash * 255 / 10);
        if (blink) c = hex565(C_FLASH);
        int y = pile[i].r * PITCH + fall;
        if (y < GFX_H) gfx_cell(pile[i].c * PITCH, y, CELL, c);
    }
}

static void draw_rain(void)
{
    color_t bg = hex565(C_BG);
    for (int i = 0; i < ndrops; i++) {
        const drop_t *d = &drops[i];
        int head = (int)floorf(d->y);
        if (d->blink) {
            bool on = (d->blink / 3) % 2 == 0;
            gfx_cell(d->c * PITCH, head * PITCH, CELL, hex565(on ? C_DEEP : C_FLASH));
            continue;
        }
        for (int k = d->len; k >= 0; k--) {
            int r = head - k;
            if (r < top_row[d->c] || r > bottom_row[d->c] || r > top_free[d->c]) continue;
            float t = k == 0 ? 1.0f : 0.75f * (1.0f - (float)k / (d->len + 1));
            color_t col;
            if (d->kind == K_SHARE) col = k == 0 ? hex565(d->col) : gfx_mix(bg, hex565(C_SHARE_T), (int)(t * 255));
            else if (d->kind == K_FILL) col = k == 0 ? hex565(d->col) : gfx_mix(bg, hex565(d->col), (int)(t * 200));
            else col = gfx_mix(bg, hex565(k == 0 ? C_HEAD : C_TRAIL), (int)(t * 255));
            gfx_cell(d->c * PITCH, r * PITCH, CELL, col);
        }
    }
}

static void draw_weather_icon(int x, int y, int code)
{
    // 28 x 24 box. Codes follow the WMO table used by Open-Meteo.
    color_t bg = hex565(C_BG), sun = hex565(C_DEEP), cloud = hex565(C_LIGHT), drop = hex565(C_MID);
    bool has_sun = code <= 2, has_cloud = code >= 2;
    if (has_sun) gfx_disc(x + (has_cloud ? 10.5f : 14), y + (has_cloud ? 9.5f : 12), has_cloud ? 6 : 8, sun);
    if (code == 45 || code == 48) {
        for (int i = 0; i < 3; i++) gfx_rect(x + 3 + i * 2, y + 7 + i * 5, 22 - i * 4, 2, cloud);
        return;
    }
    if (!has_cloud) return;
    float cx = x + 15, cy = y + 14;
    const float blobs[4][3] = { { -6, 3, 4.5f }, { 0, -1, 6.5f }, { 6, 2, 5 }, { 0, 4, 4.5f } };
    for (int i = 0; i < 4; i++) gfx_disc(cx + blobs[i][0], cy + blobs[i][1], blobs[i][2] + 1.5f, bg);
    gfx_rect((int)cx - 7, (int)cy + 2, 15, 7, bg);
    for (int i = 0; i < 4; i++) gfx_disc(cx + blobs[i][0], cy + blobs[i][1], blobs[i][2], cloud);
    gfx_rect((int)cx - 6, (int)cy + 3, 13, 5, cloud);
    bool rain = (code >= 51 && code <= 67) || (code >= 80 && code <= 82);
    bool snow = (code >= 71 && code <= 77) || code == 85 || code == 86;
    if (rain) for (int i = 0; i < 3; i++) gfx_rect(x + 9 + i * 5, y + 22, 2, 3, drop);
    if (snow) for (int i = 0; i < 3; i++) gfx_disc(x + 10 + i * 5, y + 23, 1.3f, drop);
    if (code >= 95) { gfx_rect(x + 14, y + 20, 3, 3, sun); gfx_rect(x + 12, y + 23, 3, 2, sun); }
}

static void fmt_time(char *b, int hh, int mm, bool ok)
{
    if (ok) snprintf(b, 8, "%02d:%02d", hh, mm);
    else strcpy(b, "--:--");
}

// Text over the pile, with a ring of background colour so it stays readable.
// The text and its ring are turned into alpha masks once, and only blended
// each frame; they are rebuilt when the text changes.
typedef struct { const font_t *f; char s[24]; int sp, cx, base, x0, y0, w, h, cap; uint8_t *ink, *halo; } tcache_t;
static tcache_t tcache[8];

static void htext(const font_t *f, int cx, int base, const char *t, color_t ink, int sp)
{
#ifdef UI_NO_TEXT_CACHE  // previous method, kept for the host benchmark
    static const int8_t oo[8][2] = { {-2,0},{2,0},{0,-2},{0,2},{-2,-2},{2,-2},{-2,2},{2,2} };
    for (int i = 0; i < 8; i++) gfx_text_center(f, cx + oo[i][0], base + oo[i][1], t, hex565(C_BG), sp);
    gfx_text_center(f, cx, base, t, ink, sp);
    return;
#endif
    tcache_t *c = NULL;
    for (int i = 0; i < 8 && !c; i++)  // same place and font: same slot
        if (tcache[i].f == f && tcache[i].cx == cx && tcache[i].base == base) c = &tcache[i];
    for (int i = 0; i < 8 && !c; i++)
        if (!tcache[i].f) c = &tcache[i];
    if (!c) c = &tcache[0];
    if (c->f != f || c->sp != sp || c->cx != cx || c->base != base || strncmp(c->s, t, sizeof(c->s))) {
        int tw = gfx_text_width(f, t, sp);
        int w = tw + 8, h = f->ascent + f->descent + 8;
        if (w * h > c->cap) {
            free(c->ink);
            free(c->halo);
            c->ink = malloc(w * h);
            c->halo = malloc(w * h);
            c->cap = (c->ink && c->halo) ? w * h : 0;
        }
        if (!c->cap) {  // no memory: draw directly, without the cache
            c->f = NULL;
            gfx_text_center(f, cx, base, t, ink, sp);
            return;
        }
        c->f = f; c->sp = sp; c->cx = cx; c->base = base;
        snprintf(c->s, sizeof(c->s), "%s", t);
        c->w = w; c->h = h;
        c->x0 = cx - tw / 2 - 4;
        c->y0 = base - f->ascent - 4;
        memset(c->ink, 0, w * h);
        gfx_text_mask(f, 4, f->ascent + 4, t, sp, c->ink, w, h);
        static const int8_t o[8][2] = { {-2,0},{2,0},{0,-2},{0,2},{-2,-2},{2,-2},{-2,2},{2,2} };
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                int a = 0;
                for (int k = 0; k < 8; k++) {
                    int xx = x - o[k][0], yy = y - o[k][1];
                    if ((unsigned)xx < (unsigned)w && (unsigned)yy < (unsigned)h && c->ink[yy * w + xx] > a) a = c->ink[yy * w + xx];
                }
                c->halo[y * w + x] = (uint8_t)a;
            }
    }
    gfx_mask(c->x0, c->y0, c->w, c->h, c->halo, hex565(C_BG));
    gfx_mask(c->x0, c->y0, c->w, c->h, c->ink, ink);
}

static void screen_mining(const ui_model_t *m)
{
    color_t ink = hex565(C_INK);
    gfx_clear(hex565(C_BG));
    draw_rain();
    draw_pile();
    char b[16];
    fmt_time(b, m->hh, m->mm, m->time_ok);
    htext(&font_15, 120, gfx_baseline(&font_15, 60, 18), b, ink, 0);
    float khs = m->khs;
    if (khs >= 1000) snprintf(b, sizeof(b), "%.1f", khs / 1000.0f);
    else snprintf(b, sizeof(b), "%d", (int)(khs + 0.5f));
    htext(&font_big, 120, gfx_baseline(&font_big, 87, 66), b, ink, -2);
    htext(&font_17, 120, gfx_baseline(&font_17, 153, 20), khs >= 1000 ? "MH/s" : "kH/s", ink, 0);
    const char *warn = !m->wifi_ok ? TR("Wi-Fi absent", "no Wi-Fi") : m->pool == 0 ? TR("pool hors ligne", "pool offline") : m->pool == 1 ? TR("connexion au pool…", "connecting to pool…") : NULL;
    if (warn) htext(&font_15, 120, 46, warn, ink, 0);
    else if (m->low_battery) htext(&font_15b, 120, 46, TR("batterie faible", "low battery"), hex565(C_DEEP), 0);
    else if (m->block_height) {
        char hb[24];
        unsigned long h = m->block_height;
        snprintf(hb, sizeof(hb), TR("Bloc %lu %03lu", "Block %lu,%03lu"), h / 1000, h % 1000);
        htext(&font_15, 120, 46, hb, gfx_mix(ink, hex565(C_BG), 70), 0);
    }
}

static void screen_clock(const ui_model_t *m)
{
    color_t ink = hex565(C_INK);
    gfx_clear(hex565(C_BG));
    gfx_clip(186, GFX_H);  // on the clock, only the bottom of the pile shows, under the alarm line
    draw_pile();
    gfx_clip(0, GFX_H);
    char b[16];
    if (m->city[0]) htext(&font_15, 120, gfx_baseline(&font_15, 25, 16), m->city, ink, 0);
    if (m->weather_ok) {
        snprintf(b, sizeof(b), "%d°", m->temp);
        int tw = gfx_text_width(&font_22, b, 0);
        int total = 28 + 7 + tw, x = 120 - total / 2;
        draw_weather_icon(x, 44, m->wcode);
        gfx_text(&font_22, x + 35, gfx_baseline(&font_22, 43, 26), b, ink, 0);
    }
    fmt_time(b, m->hh, m->mm, m->time_ok);
    htext(&font_big, 120, gfx_baseline(&font_big, 74, 68), b, ink, -2);
    htext(&font_17, 120, gfx_baseline(&font_17, 147, 20), m->date, ink, 0);
    if (m->alarm_on) {
        int tw = gfx_text_width(&font_15, m->alarm_text, 0);
        int x = 120 - (13 + 5 + tw) / 2, y = 171;
        // small bell
        gfx_disc(x + 6.5f, y + 5, 4.5f, ink);
        gfx_rect(x + 2, y + 5, 10, 5, ink);
        gfx_rect(x, y + 10, 14, 2, ink);
        gfx_disc(x + 6.5f, y + 13, 1.6f, ink);
        gfx_text(&font_15, x + 18, gfx_baseline(&font_15, 169, 16), m->alarm_text, ink, 0);
    }
}

static void screen_alarm_set(const ui_model_t *m)
{
    color_t bg = hex565(m->set_night ? 0x000000 : C_BG);
    color_t ink = hex565(m->set_night ? 0xc7704b : C_INK);
    gfx_clear(bg);
    gfx_text_center(&font_15, 120, gfx_baseline(&font_15, 23, 18), TR("Réveil", "Alarm"), ink, 0);
    gfx_pill(28, 96, 184, 48, hex565(m->set_night ? 0x2a1610 : 0xfbd0bb));
    const struct { float pos; int n; int cx; } cols[2] = { { m->set_h, 24, 84 }, { m->set_m, 60, 156 } };
    gfx_clip(44, 182);  // the wheels stay between the title and the switch
    for (int k = 0; k < 2; k++) {
        int base = (int)floorf(cols[k].pos);
        for (int i = base - 2; i <= base + 3; i++) {
            float y = 120 + (i - cols[k].pos) * 48;
            float d = fabsf(y - 120) / 48;
            if (d > 2.0f) continue;
            int v = ((i % cols[k].n) + cols[k].n) % cols[k].n;
            char b[4] = { (char)('0' + v / 10), (char)('0' + v % 10), 0 };
            float t = d * 0.5f;
            if (t > 0.9f) t = 0.9f;
            gfx_text_center(&font_wheel, cols[k].cx, gfx_digit_baseline(&font_wheel, (int)lroundf(y)), b,
                            gfx_mix(ink, bg, (int)(t * 255)), -1);
        }
    }
    gfx_clip(0, GFX_H);
    gfx_text_center(&font_wheel, 120, gfx_digit_baseline(&font_wheel, 118), ":", ink, 0);
    if (m->set_on) {
        gfx_pill(70, 184, 100, 30, hex565(m->set_night ? 0x7a3b2e : C_DEEP));
        gfx_text_center(&font_15, 120, 204, TR("Activé", "On"), hex565(m->set_night ? 0xf0c2a8 : 0xffffff), 0);
    } else {
        gfx_pill(70, 184, 100, 30, hex565(m->set_night ? 0x5a2c22 : 0xe0a58b));
        gfx_pill(71, 185, 98, 28, bg);
        gfx_text_center(&font_15, 120, 204, TR("Désactivé", "Off"), ink, 0);
    }
}

static void screen_qr(const ui_model_t *m)
{
    color_t ink = hex565(C_INK);
    gfx_clear(hex565(C_BG));
    gfx_text_center(&font_15, 120, gfx_baseline(&font_15, 23, 18), TR("Réglages", "Settings"), ink, 0);
    if (m->qr_n > 0) {
        int ms = 116 / m->qr_n;  // module size in pixels
        if (ms < 3) ms = 3;
        int side = ms * m->qr_n, quiet = 2 * ms;
        int x0 = 120 - side / 2, y0 = 120 - side / 2;
        gfx_rect(x0 - quiet, y0 - quiet, side + 2 * quiet, side + 2 * quiet, hex565(0xfff6f0));
        for (int y = 0; y < m->qr_n; y++)
            for (int x = 0; x < m->qr_n; x++) {
                int i = y * m->qr_n + x;
                if (m->qr[i >> 3] & (1 << (i & 7))) gfx_rect(x0 + x * ms, y0 + y * ms, ms, ms, ink);
            }
    }
    gfx_text_center(&font_15, 120, gfx_baseline(&font_15, 190, 16), m->qr_caption, ink, 0);
}

// vertical pill: rounded top and bottom
static void vpill(int x, int y, int w, int h, color_t c)
{
    float r = w / 2.0f;
    gfx_rect(x, y + w / 2, w, h - w, c);
    gfx_disc(x + r - 0.5f, y + r - 0.5f, r, c);
    gfx_disc(x + r - 0.5f, y + h - r - 0.5f, r, c);
}

static void draw_sun(int cx, int cy, color_t c)
{
    gfx_disc(cx, cy, 4.5f, c);
    for (int i = 0; i < 8; i++) {
        float a = i * 0.785398f;
        gfx_disc(cx + 8.5f * cosf(a), cy + 8.5f * sinf(a), 1.6f, c);
    }
}

static void draw_speaker(int cx, int cy, int level, color_t c)
{
    gfx_rect(cx - 10, cy - 3, 5, 7, c);
    for (int i = 0; i < 8; i++) gfx_rect(cx - 5 + i, cy - 3 - i / 2 - (i & 1), 1, 7 + 2 * (i / 2) + 2 * (i & 1), c);
    for (int k = 0; k < level; k++) {  // sound waves, as dotted arcs
        float r = 7.0f + k * 4.5f;
        for (float a = -0.75f; a <= 0.76f; a += 0.07f) gfx_disc(cx + 2 + r * cosf(a), cy + 0.5f + r * sinf(a), 1.1f, c);
    }
}

static void screen_levels(const ui_model_t *m)
{
    bool dark = m->set_night;
    color_t bg = hex565(dark ? 0x000000 : C_BG);
    color_t ink = hex565(dark ? 0xc7704b : C_INK);
    color_t track = hex565(dark ? 0x2a1610 : 0xfbd0bb);
    color_t fill = hex565(dark ? 0x7a3b2e : C_MID);
    color_t fill_on = hex565(dark ? 0x9a4a38 : C_DEEP);
    gfx_clear(bg);
    gfx_text_center(&font_15, 120, gfx_baseline(&font_15, 23, 18), dark ? TR("Nuit", "Night") : TR("Lumière et son", "Light and sound"), ink, 0);
    const int xs[2] = { 120 - 14 - LV_W, 120 + 14 };
    const int vals[2] = { m->lv_bright, m->lv_vol };
    for (int k = 0; k < 2; k++) {
        int x = xs[k];
        vpill(x, LV_TOP, LV_W, LV_H, track);
        int v = vals[k] < 0 ? 0 : vals[k] > 100 ? 100 : vals[k];
        int top = LV_TOP + LV_H - (LV_H * v + 50) / 100;
        gfx_clip(top, LV_TOP + LV_H);
        vpill(x, LV_TOP, LV_W, LV_H, m->lv_drag == k ? fill_on : fill);
        gfx_clip(0, GFX_H);
        // icon at the bottom of the bar, light on the filled part
        color_t ic = v > 24 ? hex565(dark ? 0xf0c2a8 : 0xffffff) : ink;
        if (k == 0) draw_sun(x + LV_W / 2, LV_TOP + LV_H - 22, ic);
        else draw_speaker(x + LV_W / 2 - 2, LV_TOP + LV_H - 22, v == 0 ? 0 : v < 40 ? 1 : v < 75 ? 2 : 3, ic);
    }
    gfx_text_center(&font_15, xs[0] + LV_W / 2, gfx_baseline(&font_15, 192, 16), TR("Lumière", "Light"), ink, 0);
    gfx_text_center(&font_15, xs[1] + LV_W / 2, gfx_baseline(&font_15, 192, 16), m->lv_vol ? TR("Son", "Sound") : TR("Muet", "Mute"), ink, 0);
}

static void draw_dots(const ui_model_t *m)
{
    if (m->page < 0) return;
    bool dark = (m->screen == SCR_ALARM_SET || m->screen == SCR_LEVELS) && m->set_night;
    color_t ink = hex565(dark ? 0xc7704b : C_INK), bg = hex565(dark ? 0x000000 : C_BG);
    int n = m->npages > 0 ? m->npages : 4;
    for (int i = 0; i < n; i++) {
        float cx = 120 - (n - 1) * 5.5f + i * 11;
        gfx_disc(cx, 222, 4, bg);
        gfx_disc(cx, 222, 3, i == m->page ? ink : gfx_mix(ink, bg, 165));
    }
}

static void draw_toast(const ui_model_t *m)
{
    if (!m->toast[0]) return;
    bool dark = m->screen == SCR_NIGHT;
    gfx_pill(50, 195, 140, 28, hex565(dark ? 0x2a1610 : C_INK));
    gfx_text_center(&font_15, 120, 214, m->toast, hex565(dark ? 0xc7704b : C_BG), 0);
}

static void screen_night(const ui_model_t *m)
{
    gfx_clear(0);
    char b[16];
    fmt_time(b, m->hh, m->mm, m->time_ok);
    gfx_text_center(&font_night, 120, 146, b, hex565(C_NIGHT), -2);
}

static void screen_alarm(const ui_model_t *m, uint32_t now)
{
    static const uint32_t ramp[6] = { 0xffdac6, 0xffd2bb, 0xfdc9b0, 0xfbbfa3, 0xf9b496, 0xf7a989 };
    color_t ink = hex565(C_INK), bg = hex565(C_BG);
    gfx_clear(bg);
    float lvl = m->alarm_level < 0 ? 0 : m->alarm_level > 1 ? 1 : m->alarm_level;
    float wave = 0.5f + 0.5f * sinf(now / 900.0f);
    for (int r = 0; r < N; r++) {
        for (int c = 0; c < N; c++) {
            int x = c * PITCH + 6 - 120, y = r * PITCH + 6 - 120;
            if (x * x + y * y >= 126 * 126) continue;
            float rise = (float)(N - 1 - r) / (N - 1);  // 0 at the bottom row
            if (rise > lvl * 1.05f) continue;
            uint32_t h = (uint32_t)(c * 2654435761u ^ r * 40503u);
            int k = (int)((float)r / (N - 1) * 5 + ((h & 255) / 255.0f - 0.5f) * 1.6f + 0.5f);
            if (k < 0) k = 0;
            if (k > 5) k = 5;
            color_t col = hex565(ramp[k]);
            if (((h >> 8) & 31) == 0) col = gfx_mix(col, hex565(C_MID), (int)(wave * 160));
            gfx_cell(c * PITCH, r * PITCH, CELL, col);
        }
    }
    char b[16];
    fmt_time(b, m->hh, m->mm, m->time_ok);
    if (b[0] == '0') memmove(b, b + 1, strlen(b));
    gfx_text_center(&font_17, 120, gfx_baseline(&font_17, 52, 20), TR("Bonjour", "Good morning"), ink, 0);
    gfx_text_center(&font_huge, 120, gfx_baseline(&font_huge, 80, 75), b, ink, -2);
    gfx_text_center(&font_15, 120, gfx_baseline(&font_15, 168, 18), TR("Touche pour arrêter", "Touch to stop"), ink, 0);
}

static void screen_lines(const ui_model_t *m, const char *title)
{
    color_t ink = hex565(C_INK);
    gfx_clear(hex565(C_BG));
    gfx_text_center(&font_22, 120, 62, title, ink, 0);
    int y = 96;
    for (int i = 0; i < 5; i++) {
        if (!m->lines[i][0]) continue;
        const font_t *f = (m->lines[i][0] == '*') ? &font_15b : &font_15;
        const char *s = m->lines[i][0] == '*' ? m->lines[i] + 1 : m->lines[i];
        gfx_text_center(f, 120, y, s, ink, 0);
        y += 22;
    }
}

static void screen_block(uint32_t now)
{
    bool on = (now / 400) % 2;
    gfx_clear(hex565(on ? C_DEEP : C_MID));
    color_t w = hex565(C_FLASH);
    gfx_text_center(&font_22, 120, 112, TR("BLOC TROUVÉ !", "BLOCK FOUND!"), w, 1);
    gfx_text_center(&font_15, 120, 140, TR("Regarde ton pool", "Check your pool"), w, 0);
}

int ui_render(const ui_model_t *m, uint32_t now)
{
    if (last_step == 0 || now - last_step > 1000) last_step = now - STEP_MS;
    int steps = 0;
    while (now - last_step >= STEP_MS && steps < 6) {
        consume_events(m);
        sim_step();
        last_step += STEP_MS;
        steps++;
    }
    switch (m->screen) {
    case SCR_MINING: screen_mining(m); draw_dots(m); draw_toast(m); return 50;
    case SCR_CLOCK: screen_clock(m); draw_dots(m); draw_toast(m); return m->toast[0] || ndrops || sweep || m->page >= 0 ? 50 : 200;
    case SCR_NIGHT: screen_night(m); draw_toast(m); return m->toast[0] ? 100 : 1000;
    case SCR_ALARM_SET: screen_alarm_set(m); draw_dots(m); return 33;
    case SCR_QR: screen_qr(m); draw_dots(m); return m->page >= 0 ? 50 : 500;
    case SCR_LEVELS: screen_levels(m); draw_dots(m); return m->lv_drag >= 0 || m->page >= 0 ? 33 : 200;
    case SCR_ALARM: screen_alarm(m, now); return 66;
    case SCR_SETUP: screen_lines(m, TR("Réglages", "Settings")); return 500;
    case SCR_INFO: screen_lines(m, TR("Réglages", "Settings")); return 500;
    case SCR_BLOCK: screen_block(now); return 100;
    }
    return 100;
}
