#pragma once
#include <stdint.h>
#include <stdbool.h>

// SpotPear ESP32-S3 1.28" round ball (GC9A01 240x240, CST816 touch, ES8311 audio)

void board_init(void);
void board_backlight(int percent);           // 0..100
void board_lcd_flush(const uint16_t *fb);
int64_t board_lcd_copy_us(void);  // total time spent copying pictures for the screen    // full 240x240 RGB565 frame
// Raw touch: true while a finger (or the BOOT key) is down; x, y in screen pixels.
bool board_touch_read(int *x, int *y);
bool board_boot_button(void);                // BOOT key held
int board_battery_percent(void);             // -1 if unknown
bool board_charging(void);

void board_audio_alarm(bool on, int volume);  // gentle melody rising to volume (percent)
void board_audio_test(int volume, int ms);     // play the melody briefly at this volume
