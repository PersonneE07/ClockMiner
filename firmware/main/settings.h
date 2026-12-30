#pragma once
#include <stdint.h>
#include <stdbool.h>

typedef struct {
    char ssid[33];
    char pass[65];
    char address[100];    // bitcoin address that receives the reward
    char worker[32];
    char pool_host[64];
    uint16_t pool_port;
    char city[48];
    char geo_city[48];    // city the coordinates below belong to
    float lat, lon;
    uint8_t alarm_on;
    uint8_t alarm_h, alarm_m;
    uint8_t alarm_days;   // bit 0 = Monday ... bit 6 = Sunday
    uint8_t alarm_sound;
    uint8_t sunrise_min;  // light ramp before the alarm
    uint8_t night_on;
    uint8_t night_from_h, night_from_m, night_to_h, night_to_m;
    uint8_t bright_day, bright_night;  // percent
    uint8_t start_screen;              // 0 mining, 1 clock
    uint8_t touch_flip_x, touch_flip_y;  // in case the touch panel is mounted the other way
    uint8_t alarm_volume;              // percent (added later)
    uint8_t lang;                      // 0 French, 1 English (added later)
    char pool2_host[64];               // backup pool, empty for none (added later: keep new fields last)
    uint16_t pool2_port;
} settings_t;

extern settings_t g_set;

// text in the language chosen in the settings
#define TR(fr, en) (g_set.lang == 1 ? (en) : (fr))

void settings_load(void);
void settings_save(void);
// Saves from a small background task, so the screen never waits for the flash.
void settings_save_later(void);
void settings_defaults(settings_t *s);
bool settings_configured(void);
