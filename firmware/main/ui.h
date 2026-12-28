#pragma once
#include <stdint.h>
#include <stdbool.h>

typedef enum {
    SCR_MINING,   // hashrate + falling squares
    SCR_CLOCK,    // time, date, weather
    SCR_NIGHT,    // black, time only
    SCR_ALARM,    // wake-up: squares fill the ball
    SCR_SETUP,    // first start: how to join the settings page
    SCR_INFO,     // settings address and code, stats
    SCR_BLOCK,    // a real block was found
    SCR_ALARM_SET,// wheels to set the alarm
    SCR_QR,       // QR code that opens the settings page
    SCR_LEVELS,   // brightness and volume bars
} screen_t;

typedef struct {
    screen_t screen;
    bool time_ok;
    int hh, mm;
    char date[40];
    float khs;
    int pool;          // 0 offline, 1 connecting, 2 mining
    bool wifi_ok;
    uint32_t candidates;  // monotonic count of filtered hashes (rain drops)
    uint32_t shares;      // monotonic count of shares found (blinking squares)
    uint32_t blocks;      // monotonic count of new network blocks (pile reset)
    int block_age_s;      // seconds since the last network block, -1 if unknown
    bool weather_ok;
    int temp, wcode;
    char city[48];        // shown above the weather
    float alarm_level;    // 0..1 fill of the wake-up screen
    char lines[5][64];    // setup / info screens
    float set_h, set_m;   // wheel positions (continuous while the finger moves)
    bool set_on;          // alarm switch on the setting screen
    bool set_night;       // dark colours for the setting screen at night
    bool alarm_on;        // bell under the date on the clock
    char alarm_text[8];
    char toast[32];       // short confirmation bubble, empty = none
    int qr_n;             // QR code size in modules, 0 = none
    uint8_t qr[180];      // modules, row by row, one bit each
    char qr_caption[40];  // line under the QR code
    int page;             // 0..4 for the page dots, -1 = no dots
    int npages;           // number of page dots
    uint32_t block_height;// latest Bitcoin block, 0 if unknown
    int lv_bright, lv_vol;// 0..100, bars of the levels page
    int lv_drag;          // bar under the finger: -1 none, 0 light, 1 sound
    bool low_battery;
} ui_model_t;

// levels page bars: top, height and width in pixels
#define LV_TOP 54
#define LV_H 128
#define LV_W 54

void ui_init(uint32_t seed);
// Draws the model into the bound frame buffer. Returns the delay in ms before
// the next frame is useful.
int ui_render(const ui_model_t *m, uint32_t now_ms);
// for tests
int ui_pile_count(void);
int ui_pile_target(void);
int ui_pile_capacity(void);
