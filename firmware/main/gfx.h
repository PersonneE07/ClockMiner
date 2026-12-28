#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "fonts.h"

#define GFX_W 240
#define GFX_H 240

typedef uint16_t color_t;

static inline color_t hex565(uint32_t hex)
{
    uint8_t r = hex >> 16, g = hex >> 8, b = hex;
    return (color_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

void gfx_bind(uint16_t *fb);
uint16_t *gfx_fb(void);
void gfx_clear(color_t c);
// limit drawing to rows y0..y1-1 (gfx_clip(0, GFX_H) to reset)
void gfx_clip(int y0, int y1);
void gfx_rect(int x, int y, int w, int h, color_t c);
// small square with softened corners (the falling "cells")
void gfx_cell(int x, int y, int size, color_t c);
// anti-aliased filled disc
void gfx_disc(float cx, float cy, float r, color_t c);
color_t gfx_mix(color_t a, color_t b, int t255);
// horizontal pill (rounded ends)
void gfx_pill(int x, int y, int w, int h, color_t c);
// text drawn into an alpha mask, and an alpha mask blended onto the screen
void gfx_text_mask(const font_t *f, int x, int base, const char *s, int tracking, uint8_t *mask, int mw, int mh);
void gfx_mask(int x0, int y0, int w, int h, const uint8_t *m, color_t c);

int gfx_text_width(const font_t *f, const char *s, int tracking);
int gfx_text(const font_t *f, int x, int baseline, const char *s, color_t c, int tracking);
void gfx_text_center(const font_t *f, int cx, int baseline, const char *s, color_t c, int tracking);
// baseline for a text box laid out like CSS: box top + line height
int gfx_baseline(const font_t *f, int top, int line_h);
// baseline that centres digits vertically on cy
int gfx_digit_baseline(const font_t *f, int cy);
