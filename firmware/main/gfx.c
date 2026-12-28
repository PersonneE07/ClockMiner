#include "gfx.h"
#include <string.h>
#include <math.h>

static uint16_t *fb;
static int clip0 = 0, clip1 = GFX_H;

void gfx_clip(int y0, int y1) { clip0 = y0 < 0 ? 0 : y0; clip1 = y1 > GFX_H ? GFX_H : y1; }

void gfx_bind(uint16_t *buf) { fb = buf; }
uint16_t *gfx_fb(void) { return fb; }

void gfx_clear(color_t c)
{
    for (int i = 0; i < GFX_W * GFX_H; i++) fb[i] = c;
}

void gfx_rect(int x, int y, int w, int h, color_t c)
{
    int x0 = x < 0 ? 0 : x, y0 = y < clip0 ? clip0 : y;
    int x1 = x + w > GFX_W ? GFX_W : x + w, y1 = y + h > clip1 ? clip1 : y + h;
    for (int j = y0; j < y1; j++) {
        uint16_t *p = fb + j * GFX_W;
        for (int i = x0; i < x1; i++) p[i] = c;
    }
}

color_t gfx_mix(color_t a, color_t b, int t)
{
    if (t <= 0) return a;
    if (t >= 255) return b;
    int ar = a >> 11, ag = (a >> 5) & 63, ab = a & 31;
    int br = b >> 11, bg = (b >> 5) & 63, bb = b & 31;
    int r = ar + ((br - ar) * t + 127) / 255;
    int g = ag + ((bg - ag) * t + 127) / 255;
    int bl = ab + ((bb - ab) * t + 127) / 255;
    return (color_t)((r << 11) | (g << 5) | bl);
}

static inline void blend(int x, int y, color_t c, int t)
{
    if ((unsigned)x >= GFX_W || y < clip0 || y >= clip1 || t <= 0) return;
    uint16_t *p = fb + y * GFX_W + x;
    *p = gfx_mix(*p, c, t);
}

void gfx_cell(int x, int y, int s, color_t c)
{
    gfx_rect(x + 1, y, s - 2, 1, c);
    gfx_rect(x, y + 1, s, s - 2, c);
    gfx_rect(x + 1, y + s - 1, s - 2, 1, c);
    blend(x, y, c, 110); blend(x + s - 1, y, c, 110);
    blend(x, y + s - 1, c, 110); blend(x + s - 1, y + s - 1, c, 110);
}

void gfx_disc(float cx, float cy, float r, color_t c)
{
    int x0 = (int)floorf(cx - r - 1), x1 = (int)ceilf(cx + r + 1);
    int y0 = (int)floorf(cy - r - 1), y1 = (int)ceilf(cy + r + 1);
    for (int y = y0; y <= y1; y++) {
        for (int x = x0; x <= x1; x++) {
            float dx = x + 0.5f - cx, dy = y + 0.5f - cy;
            float d = sqrtf(dx * dx + dy * dy);
            float cov = r + 0.5f - d;
            if (cov <= 0) continue;
            blend(x, y, c, cov >= 1 ? 255 : (int)(cov * 255));
        }
    }
}

static uint32_t utf8_next(const char **s)
{
    const unsigned char *p = (const unsigned char *)*s;
    uint32_t c = *p++;
    if (c >= 0xC0 && c < 0xE0 && *p) { c = ((c & 0x1F) << 6) | (*p++ & 0x3F); }
    else if (c >= 0xE0 && c < 0xF0 && p[0] && p[1]) { c = ((c & 0x0F) << 12) | ((p[0] & 0x3F) << 6) | (p[1] & 0x3F); p += 2; }
    *s = (const char *)p;
    return c;
}

static const glyph_t *find(const font_t *f, uint32_t cp)
{
    int lo = 0, hi = f->count - 1;
    while (lo <= hi) {
        int m = (lo + hi) / 2;
        if (f->glyphs[m].cp == cp) return &f->glyphs[m];
        if (f->glyphs[m].cp < cp) lo = m + 1; else hi = m - 1;
    }
    return NULL;
}

int gfx_text_width(const font_t *f, const char *s, int tracking)
{
    int w = 0, n = 0;
    while (*s) {
        const glyph_t *g = find(f, utf8_next(&s));
        if (!g) g = find(f, '?');
        if (g) { w += g->adv + tracking; n++; }
    }
    return n ? w - tracking : 0;
}

int gfx_text(const font_t *f, int x, int base, const char *s, color_t c, int tracking)
{
    int pen = x;
    while (*s) {
        const glyph_t *g = find(f, utf8_next(&s));
        if (!g) g = find(f, '?');
        if (!g) continue;
        const uint8_t *bmp = f->bmp + g->off;
        int gx = pen + g->xoff, gy = base + g->yoff;
        for (int j = 0; j < g->h; j++) {
            for (int i = 0; i < g->w; i++) {
                int idx = j * g->w + i;
                int a = (idx & 1) ? (bmp[idx >> 1] & 15) : (bmp[idx >> 1] >> 4);
                if (a) blend(gx + i, gy + j, c, a * 17);
            }
        }
        pen += g->adv + tracking;
    }
    return pen - x;
}

// Text into an alpha mask (0..255) of mw x mh pixels instead of the screen.
void gfx_text_mask(const font_t *f, int x, int base, const char *s, int tracking, uint8_t *mask, int mw, int mh)
{
    int pen = x;
    while (*s) {
        const glyph_t *g = find(f, utf8_next(&s));
        if (!g) g = find(f, '?');
        if (!g) continue;
        const uint8_t *bmp = f->bmp + g->off;
        int gx = pen + g->xoff, gy = base + g->yoff;
        for (int j = 0; j < g->h; j++) {
            int y = gy + j;
            if ((unsigned)y >= (unsigned)mh) continue;
            for (int i = 0; i < g->w; i++) {
                int xx = gx + i;
                if ((unsigned)xx >= (unsigned)mw) continue;
                int idx = j * g->w + i;
                int a = ((idx & 1) ? (bmp[idx >> 1] & 15) : (bmp[idx >> 1] >> 4)) * 17;
                uint8_t *p = mask + y * mw + xx;
                if (a > *p) *p = (uint8_t)a;
            }
        }
        pen += g->adv + tracking;
    }
}

void gfx_mask(int x0, int y0, int w, int h, const uint8_t *m, color_t c)
{
    for (int j = 0; j < h; j++) {
        int y = y0 + j;
        if (y < clip0 || y >= clip1) continue;
        const uint8_t *row = m + j * w;
        uint16_t *p = fb + y * GFX_W;
        for (int i = 0; i < w; i++) {
            int a = row[i], x = x0 + i;
            if (!a || (unsigned)x >= GFX_W) continue;
            p[x] = a >= 255 ? c : gfx_mix(p[x], c, a);
        }
    }
}

void gfx_text_center(const font_t *f, int cx, int base, const char *s, color_t c, int tracking)
{
    gfx_text(f, cx - gfx_text_width(f, s, tracking) / 2, base, s, c, tracking);
}

int gfx_baseline(const font_t *f, int top, int line_h)
{
    int content = f->ascent + f->descent;
    return top + (line_h - content) / 2 + f->ascent;
}

void gfx_pill(int x, int y, int w, int h, color_t c)
{
    float r = h / 2.0f;
    gfx_rect(x + (int)r, y, w - 2 * (int)r, h, c);
    gfx_disc(x + r, y + r, r, c);
    gfx_disc(x + w - r, y + r, r, c);
}

int gfx_digit_baseline(const font_t *f, int cy)
{
    const glyph_t *g = find(f, '0');
    if (!g) return cy;
    return cy - (g->yoff + g->h / 2);
}
