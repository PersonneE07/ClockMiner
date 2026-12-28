#pragma once
#include <stdint.h>

typedef struct {
    uint16_t cp;      // unicode code point
    uint8_t w, h;     // bitmap size
    int8_t xoff, yoff;// bitmap offset from the pen position on the baseline
    uint8_t adv;      // horizontal advance
    uint32_t off;     // offset in the 4-bit bitmap data (2 pixels per byte)
} glyph_t;

typedef struct {
    const glyph_t *glyphs;
    int count;
    const uint8_t *bmp;
    uint8_t ascent, descent;
} font_t;

extern const font_t font_big, font_huge, font_night, font_wheel, font_22, font_17, font_15, font_15b;
