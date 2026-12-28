// Mini-mineur: Bitcoin lottery miner, clock and wake-up light for the SpotPear ball.
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <math.h>
#include <time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "esp_random.h"
#include "esp_attr.h"
#include "nvs_flash.h"
#include "clockcal.h"
#include "stats.h"
#include "board.h"
#include "gfx.h"
#include "ui.h"
#include "gesture.h"
#include "mining.h"
#include "stratum.h"
#include "blockclock.h"
#include "settings.h"
#include "netsvc.h"
#include "qrcodegen.h"

static const char *TAG = "app";



// The day whose alarm already rang (or was skipped) survives a restart,
// so saving settings right after the alarm does not make it ring again.
#define RTC_MAGIC 0x4d494e45
RTC_NOINIT_ATTR static uint32_t rtc_magic;
RTC_NOINIT_ATTR static int rtc_alarm_done;

#define minutes cc_minutes
#define day_key cc_day_key

static void fmt_diff(char *out, size_t n, double d)
{
    snprintf(out, n, d >= 1 ? "%.2f" : "%.4f", d);
    for (char *p = out; *p; p++) if (*p == '.') *p = ',';
}

static int wrapi(int v, int n) { return ((v % n) + n) % n; }

static const uint16_t *screen_fb;  // what the glass shows, for the live view of the settings page
const uint16_t *app_framebuffer(void) { return screen_fb; }

// ------------------------------------------------------------ alarm wheels

// pages reached by swiping left or right, in a loop
enum { P_MINING, P_CLOCK, P_ALARM, P_LEVELS, P_QR, P_COUNT };
static const screen_t PAGE_SCREEN[P_COUNT] = { SCR_MINING, SCR_CLOCK, SCR_ALARM_SET, SCR_LEVELS, SCR_QR };

static bool is_page_screen(screen_t s)
{
    return s == SCR_MINING || s == SCR_CLOCK || s == SCR_ALARM_SET || s == SCR_LEVELS || s == SCR_QR;
}

typedef struct {
    bool active;
    float h, m, h_target, m_target;  // wheel positions
    int drag_col;                    // -1 none, 0 hours, 1 minutes
    float drag_start;
    bool on;
    int64_t last_touch;
    int back;  // page to return to
} alarm_set_t;

static alarm_set_t aset;

// levels page: brightness (day or night, whichever is on now) and alarm volume
static struct { int drag; int start; } lv = { -1, 0 };

static int lv_get(int bar, bool night)
{
    return bar == 1 ? g_set.alarm_volume : night ? g_set.bright_night : g_set.bright_day;
}

static void lv_set(int bar, bool night, int v)
{
    int lo = bar == 1 ? 0 : 1;
    v = v < lo ? lo : v > 100 ? 100 : v;
    if (bar == 1) g_set.alarm_volume = v;
    else if (night) g_set.bright_night = v;
    else g_set.bright_day = v;
}

static void lv_commit(int bar, bool night)
{
    settings_save_later();
    if (bar == 1 && g_set.alarm_volume > 0) board_audio_test(g_set.alarm_volume, 1200);
}
static char toast[32];
static int64_t toast_until;

static void aset_open(int back)
{
    memset(&aset, 0, sizeof(aset));
    aset.active = true;
    aset.h = aset.h_target = g_set.alarm_h;
    aset.m = aset.m_target = g_set.alarm_m;
    aset.on = g_set.alarm_on;
    aset.drag_col = -1;
    aset.back = (back == P_MINING || back == P_CLOCK) ? back : P_MINING;
    aset.last_touch = esp_timer_get_time();
}

static void aset_close(const struct tm *tm)
{
    aset.active = false;
    int h = wrapi((int)lroundf(aset.h_target), 24), m = wrapi((int)lroundf(aset.m_target), 60);
    bool changed = h != g_set.alarm_h || m != g_set.alarm_m || aset.on != g_set.alarm_on;
    g_set.alarm_h = h;
    g_set.alarm_m = m;
    g_set.alarm_on = aset.on;
    if (!g_set.alarm_days) g_set.alarm_days = 0x1f;
    if (changed) {
        settings_save_later();
        // a time later today can still ring today
        if (minutes(h, m) > minutes(tm->tm_hour, tm->tm_min) && rtc_alarm_done == day_key(tm)) rtc_alarm_done = -1;
    }
    if (aset.on) snprintf(toast, sizeof(toast), TR("Réveil %d:%02d", "Alarm %d:%02d"), h, m);
    else snprintf(toast, sizeof(toast), "%s", TR("Réveil désactivé", "Alarm off"));
    toast_until = esp_timer_get_time() + 2500000;
}

// QR code: the settings page with its code, or the ball's own Wi-Fi when the home Wi-Fi is missing
static void build_qr(ui_model_t *m, const char *text, enum qrcodegen_Ecc ecc)
{
    static uint8_t tmp[qrcodegen_BUFFER_LEN_FOR_VERSION(6)], q[qrcodegen_BUFFER_LEN_FOR_VERSION(6)];
    m->qr_n = 0;
    memset(m->qr, 0, sizeof(m->qr));
    if (!text[0] || !qrcodegen_encodeText(text, tmp, q, ecc, 1, 6, qrcodegen_Mask_AUTO, true)) return;
    int n = qrcodegen_getSize(q);
    if (n * n > (int)sizeof(m->qr) * 8) return;
    for (int y = 0; y < n; y++)
        for (int x = 0; x < n; x++)
            if (qrcodegen_getModule(q, x, y)) {
                int i = y * n + x;
                m->qr[i >> 3] |= 1 << (i & 7);
            }
    m->qr_n = n;
}

static void aset_animate(void)
{
    if (aset.drag_col != 0) aset.h += (aset.h_target - aset.h) * 0.3f;
    if (aset.drag_col != 1) aset.m += (aset.m_target - aset.m) * 0.3f;
}

// ------------------------------------------------------------ main screen loop

// The picture is drawn in the fast internal memory when there is room for it
// next to Wi-Fi and the secure connections; otherwise in the external memory.
static uint16_t *early_fb;
static bool fb_internal;
#define INTERNAL_RESERVE (140 * 1024)  // left free for Wi-Fi, TLS and the rest
bool app_fb_internal(void) { return fb_internal; }

// Off until /status shows how much internal memory Wi-Fi really leaves
// (min_free_internal); the emulator has no Wi-Fi and gives no answer to that.
#define TRY_INTERNAL_PICTURE 0

static void reserve_framebuffer(void)
{
    size_t need = GFX_W * GFX_H * 2;
    if (TRY_INTERNAL_PICTURE && heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) >= need &&
        heap_caps_get_free_size(MALLOC_CAP_INTERNAL) >= need + INTERNAL_RESERVE) {
        early_fb = heap_caps_malloc(need, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        fb_internal = early_fb != NULL;
    }
    ESP_LOGI(TAG, "screen picture in %s memory, internal free %u", fb_internal ? "internal" : "external",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
}

static void ui_task(void *arg)
{
    uint16_t *fb = early_fb;
    if (!fb) fb = heap_caps_malloc(GFX_W * GFX_H * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!fb) fb = heap_caps_malloc(GFX_W * GFX_H * 2, MALLOC_CAP_8BIT);
    screen_fb = fb;
    uint16_t *fb2 = heap_caps_malloc(GFX_W * GFX_H * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);  // for slides
    screen_t slide_from = SCR_MINING;
    int slide_dir = -1;
    int64_t slide_start = 0;
    gfx_bind(fb);
    ui_init(esp_random());
    if (rtc_magic != RTC_MAGIC) { rtc_magic = RTC_MAGIC; rtc_alarm_done = -1; }
    static ui_model_t m;
    static gesture_t gs;
    int page = g_set.start_screen ? P_CLOCK : P_MINING;
    int64_t dots_until = 0, page_touch = 0;
    static char qr_text[140], qr_built[140];
    // after a start the day screen stays 20 s, so you can see the ball is working
    int64_t info_until = 0, peek_until = esp_timer_get_time() + 20 * 1000000LL, alarm_until = 0;
    uint32_t seen_blocks = 0;
    bool show_block = false, swallow_taps = false;
    float bright = 0;

    for (;;) {
        int64_t t0 = esp_timer_get_time();
        stats_tick();

        time_t now = time(NULL);
        struct tm tm;
        localtime_r(&now, &tm);
        m.time_ok = net_time_ok();
        m.hh = tm.tm_hour;
        m.mm = tm.tm_min;
        cc_date_text(m.date, sizeof(m.date), &tm, g_set.lang);
        m.khs = app_hashrate_khs();
        m.pool = g_pool.state;
        m.wifi_ok = net_wifi_up();
        m.candidates = g_mining.candidates;
        m.shares = g_mining.nice_found;
        extern int ui_lang;
        ui_lang = g_set.lang;
        m.blocks = bc_blocks();
        m.block_height = bc_height();
        m.npages = P_COUNT;
        m.block_age_s = bc_age_s(t0);
        stats_block_age(m.block_age_s);
        m.weather_ok = net_weather(&m.temp, &m.wcode);
        snprintf(m.city, sizeof(m.city), "%s", g_set.city);
        m.alarm_on = g_set.alarm_on;
        snprintf(m.alarm_text, sizeof(m.alarm_text), "%d:%02d", g_set.alarm_h, g_set.alarm_m);
        static int batt = -1;
        static int64_t batt_t = -10000000;
        if (t0 - batt_t >= 5000000) {  // the battery changes slowly: read it every 5 s
            batt = board_battery_percent();
            batt_t = t0;
        }
        m.low_battery = batt >= 0 && batt < 15 && !board_charging();
        int ota = net_ota_percent();
        if (ota >= 0) {
            snprintf(toast, sizeof(toast), TR("Mise à jour %d %%", "Updating %d %%"), ota);
            toast_until = t0 + 1500000;
        }
        net_update_guard(t0);
        if (t0 < toast_until) snprintf(m.toast, sizeof(m.toast), "%s", toast);
        else m.toast[0] = 0;

        net_ap_auto(t0, m.wifi_ok);

        int nowm = minutes(tm.tm_hour, tm.tm_min);
        bool night = g_set.night_on && m.time_ok &&
                     cc_in_window(nowm, minutes(g_set.night_from_h, g_set.night_from_m), minutes(g_set.night_to_h, g_set.night_to_m));

        // alarm: rings once on enabled days, sunrise light before it (also across midnight)
        cc_alarm_t al = { .on = g_set.alarm_on && m.time_ok, .h = g_set.alarm_h, .m = g_set.alarm_m,
                          .days = g_set.alarm_days, .sunrise_min = g_set.sunrise_min };
        if (!alarm_until && cc_alarm_due(&al, &tm, rtc_alarm_done)) {
            alarm_until = t0 + 30 * 60 * 1000000LL;
            rtc_alarm_done = day_key(&tm);
            board_audio_alarm(g_set.alarm_sound, g_set.alarm_volume);
            aset.active = false;
        }
        if (alarm_until && t0 > alarm_until) {
            alarm_until = 0;
            board_audio_alarm(false, 0);
        }
        int sunrise_day = -1;
        float sunrise_level = alarm_until ? 0 : cc_sunrise(&al, now, rtc_alarm_done, &sunrise_day);
        bool sunrise = sunrise_level > 0;

        if (g_mining.blocks_found != seen_blocks) {
            seen_blocks = g_mining.blocks_found;
            show_block = true;
        }

        // pick the screen
        int target_bright = night ? g_set.bright_night : g_set.bright_day;
        bool setup_needed = !settings_configured();
        if (setup_needed) {
            m.screen = SCR_SETUP;
            snprintf(m.lines[0], 64, "%s", TR("1. Rejoins le Wi-Fi", "1. Join the Wi-Fi"));
            snprintf(m.lines[1], 64, "*%s", net_ap_ssid());
            snprintf(m.lines[2], 64, TR("mot de passe %s", "password %s"), net_ap_pass());
            snprintf(m.lines[3], 64, "%s", TR("2. Ouvre 192.168.4.1", "2. Open 192.168.4.1"));
            m.lines[4][0] = 0;
            target_bright = g_set.bright_day;
        } else if (alarm_until) {
            m.screen = SCR_ALARM;
            m.alarm_level = 1;
            target_bright = g_set.bright_day;
        } else if (show_block) {
            m.screen = SCR_BLOCK;
        } else if (t0 < info_until) {
            m.screen = SCR_INFO;
            char best[24];
            fmt_diff(best, sizeof(best), g_mining.best_diff);
            snprintf(m.lines[0], 64, "%s", TR("Ouvre sur ton téléphone", "Open on your phone"));
            snprintf(m.lines[1], 64, "*http://%s", net_ip());
            snprintf(m.lines[2], 64, "Code : %s", net_code());
            snprintf(m.lines[3], 64, TR("Partages %lu · refusés %lu", "Shares %lu · rejected %lu"), (unsigned long)g_pool.accepted, (unsigned long)g_pool.rejected);
            snprintf(m.lines[4], 64, TR("Meilleur : %s", "Best: %s"), best);
        } else if (sunrise && page != P_ALARM) {
            m.screen = SCR_ALARM;
            m.alarm_level = sunrise_level;
            target_bright = g_set.bright_night + (int)((g_set.bright_day - g_set.bright_night) * sunrise_level);
        } else if (night && t0 >= peek_until) {
            if (aset.active) { aset_close(&tm); page = aset.back; }
            if (page == P_QR || page == P_LEVELS) page = P_CLOCK;
            lv.drag = -1;
            m.screen = SCR_NIGHT;
        } else if (net_ap_active() && !m.wifi_ok && page != P_ALARM && page != P_QR) {
            m.screen = SCR_SETUP;
            snprintf(m.lines[0], 64, "%s", TR("Wi-Fi introuvable", "Wi-Fi not found"));
            snprintf(m.lines[1], 64, "%s", TR("Rejoins le Wi-Fi", "Join the Wi-Fi"));
            snprintf(m.lines[2], 64, "*%s", net_ap_ssid());
            snprintf(m.lines[3], 64, TR("mot de passe %s", "password %s"), net_ap_pass());
            snprintf(m.lines[4], 64, "%s", TR("puis ouvre 192.168.4.1", "then open 192.168.4.1"));
        } else {
            if (page == P_ALARM && !aset.active) aset_open(P_MINING);
            if (page == P_ALARM) {
                aset_animate();
                m.set_h = aset.h;
                m.set_m = aset.m;
                m.set_on = aset.on;
                m.set_night = night;
                if (aset.drag_col < 0 && t0 - aset.last_touch > 6000000) { aset_close(&tm); page = aset.back; }
            }
            if (page == P_QR) {
                if (m.wifi_ok) {
                    snprintf(qr_text, sizeof(qr_text), "http://%s/?code=%s", net_ip(), net_code());
                    snprintf(m.qr_caption, sizeof(m.qr_caption), "%s", TR("Scanne pour régler", "Scan to set up"));
                } else if (net_ap_active()) {
                    snprintf(qr_text, sizeof(qr_text), "WIFI:T:WPA;S:%s;P:%s;;", net_ap_ssid(), net_ap_pass());
                    snprintf(m.qr_caption, sizeof(m.qr_caption), "%s", TR("puis ouvre 192.168.4.1", "then open 192.168.4.1"));
                } else {
                    qr_text[0] = 0;
                    snprintf(m.qr_caption, sizeof(m.qr_caption), "%s", TR("Wi-Fi absent", "no Wi-Fi"));
                }
                if (strcmp(qr_text, qr_built)) {
                    build_qr(&m, qr_text, m.wifi_ok ? qrcodegen_Ecc_MEDIUM : qrcodegen_Ecc_LOW);
                    strcpy(qr_built, qr_text);
                }
                if (t0 - page_touch > 60 * 1000000LL) page = P_MINING;  // back to the hash rate after a minute
            }
            if (page == P_LEVELS) {
                m.lv_bright = lv_get(0, night);
                m.lv_vol = g_set.alarm_volume;
                m.lv_drag = lv.drag;
                m.set_night = night;
                if (lv.drag < 0 && t0 - page_touch > 60 * 1000000LL) page = P_MINING;
            }
            m.screen = PAGE_SCREEN[page];
        }
        m.page = (t0 < dots_until && is_page_screen(m.screen)) ? page : -1;

        // at night only the night clock is dim; anything you asked for stays readable
        // (except on the levels page, which shows the real night brightness while you set it)
        if (night && m.screen != SCR_NIGHT && m.screen != SCR_ALARM && m.screen != SCR_LEVELS && target_bright < 30) target_bright = 30;
        int64_t frame_start = esp_timer_get_time();
        int delay = ui_render(&m, (uint32_t)(t0 / 1000));
        // slide between the two day screens after a swipe (about a quarter second)
        int64_t sl = t0 - slide_start;
        if (slide_start && sl < 260000 && fb2 && is_page_screen(m.screen) && is_page_screen(slide_from) && m.screen != slide_from) {
            float p = sl / 260000.0f;
            p = 1 - (1 - p) * (1 - p) * (1 - p);  // ease out
            int off = (int)((1 - p) * GFX_W);      // the new screen still has this far to travel
            ui_model_t old = m;
            old.screen = slide_from;
            gfx_bind(fb2);
            ui_render(&old, (uint32_t)(t0 / 1000));
            gfx_bind(fb);
            for (int y = 0; y < GFX_H; y++) {
                uint16_t *row = fb + y * GFX_W, *orow = fb2 + y * GFX_W;
                if (slide_dir < 0) {  // finger went left: the new screen comes from the right
                    memmove(row + off, row, (GFX_W - off) * 2);
                    memcpy(row, orow + (GFX_W - off), off * 2);
                } else {
                    memmove(row, row + off, (GFX_W - off) * 2);
                    memcpy(row + (GFX_W - off), orow, off * 2);
                }
            }
            delay = 16;
        } else {
            slide_start = 0;
        }
        int64_t rendered = esp_timer_get_time();
        int64_t copy_before = board_lcd_copy_us();
        board_lcd_flush(fb);
        stats_frame(rendered - frame_start, board_lcd_copy_us() - copy_before, esp_timer_get_time() - frame_start);

        // smooth backlight changes; a preview from the settings page applies at once
        int preview;
        if (net_preview_brightness(&preview)) bright = target_bright = preview;
        if (bright < target_bright) bright = bright + 4 > target_bright ? target_bright : bright + 4;
        else if (bright > target_bright) bright = bright - 4 < target_bright ? target_bright : bright - 4;
        board_backlight((int)bright);

        // wait, reading the touch screen every 20 ms
        int64_t until = t0 + delay * 1000LL;
        bool redraw = false;
        while (!redraw) {
            int x, y;
            bool down = board_touch_read(&x, &y);
            if (g_set.touch_flip_x) x = 239 - x;
            if (g_set.touch_flip_y) y = 239 - y;
            gevent_t ev[GESTURE_MAX_EVENTS];
            int n = gesture_feed(&gs, (uint32_t)(esp_timer_get_time() / 1000), down, x, y, ev);
            for (int i = 0; i < n; i++) {
                const gevent_t *e = &ev[i];
                int64_t now_us = esp_timer_get_time();
                if (aset.active) aset.last_touch = now_us;
                page_touch = now_us;
                if (night && m.screen != SCR_NIGHT && peek_until < now_us + 10 * 1000000LL)
                    peek_until = now_us + 10 * 1000000LL;  // at night, touching keeps the pages awake
                switch (e->type) {
                case G_DOWN:
                    // a ringing alarm stops at the first touch
                    if (alarm_until) {
                        alarm_until = 0;
                        board_audio_alarm(false, 0);
                        swallow_taps = true;
                        redraw = true;
                    }
                    break;
                case G_TAPS:
                    if (swallow_taps) { swallow_taps = false; break; }
                    if (m.screen == SCR_LEVELS) {
                        // a tap on a bar puts its level there
                        if (e->count == 1 && e->y >= LV_TOP - 8 && e->y <= LV_TOP + LV_H + 8) {
                            int bar = e->x < 120 ? 0 : 1;
                            lv_set(bar, night, (LV_TOP + LV_H - e->y) * 100 / LV_H);
                            lv_commit(bar, night);
                        }
                    } else if (aset.active && m.screen == SCR_ALARM_SET) {
                        if (e->count >= 3) { aset_close(&tm); page = aset.back; }
                        else if (e->y > 178) aset.on = !aset.on;
                    } else if (e->count >= 3 && !setup_needed &&
                               (m.screen == SCR_MINING || m.screen == SCR_CLOCK || m.screen == SCR_NIGHT || m.screen == SCR_QR)) {
                        if (m.screen == SCR_NIGHT) peek_until = now_us + 10 * 1000000LL;
                        aset_open(m.screen == SCR_NIGHT ? P_CLOCK : page);
                        page = P_ALARM;
                    } else if (show_block) {
                        show_block = false;
                    } else if (m.screen == SCR_INFO) {
                        info_until = 0;
                    } else if (m.screen == SCR_NIGHT) {
                        peek_until = now_us + 10 * 1000000LL;
                        page = P_CLOCK;
                    } else if (m.screen == SCR_ALARM && sunrise) {
                        rtc_alarm_done = sunrise_day;  // skip this alarm
                    } else if (m.screen == SCR_MINING || m.screen == SCR_CLOCK) {
                        page = page == P_MINING ? P_CLOCK : P_MINING;
                    }
                    redraw = true;
                    break;
                case G_LONG:
                    if (aset.active || setup_needed) break;
                    if (m.wifi_ok) info_until = esp_timer_get_time() + 60 * 1000000LL;
                    else net_start_ap();
                    redraw = true;
                    break;
                case G_DRAG_START:
                    if (m.screen == SCR_LEVELS && e->y >= LV_TOP - 8 && e->y <= LV_TOP + LV_H + 8) {
                        lv.drag = e->x < 120 ? 0 : 1;
                        lv.start = lv_get(lv.drag, night);
                    }
                    if (aset.active && m.screen == SCR_ALARM_SET && e->y > 50 && e->y < 178) {
                        aset.drag_col = e->x < 120 ? 0 : 1;
                        aset.drag_start = aset.drag_col == 0 ? aset.h : aset.m;
                    }
                    break;
                case G_DRAG:
                    if (lv.drag >= 0) {
                        // the level follows the finger, like the iPhone control centre
                        lv_set(lv.drag, night, lv.start - e->dy * 100 / LV_H);
                        redraw = true;
                    }
                    if (aset.active && aset.drag_col >= 0) {
                        // the numbers follow the finger: sliding up brings the next number
                        float v = aset.drag_start - e->dy / 48.0f;
                        if (aset.drag_col == 0) aset.h = aset.h_target = v;
                        else aset.m = aset.m_target = v;
                        redraw = true;
                    }
                    break;
                case G_DRAG_END:
                    if (abs(e->dx) > 40 && abs(e->dx) > 2 * abs(e->dy)) {
                        if (m.screen == SCR_NIGHT) {  // at night a swipe wakes the clock
                            peek_until = now_us + 10 * 1000000LL;
                            page = P_CLOCK;
                            redraw = true;
                            break;
                        }
                        if (!is_page_screen(m.screen) || setup_needed) break;
                        // a sideways swipe that started on a wheel is a page change, not a wheel turn
                        if (aset.drag_col == 0) aset.h = aset.h_target = aset.drag_start;
                        if (aset.drag_col == 1) aset.m = aset.m_target = aset.drag_start;
                        aset.drag_col = -1;
                        if (lv.drag >= 0) { lv_set(lv.drag, night, lv.start); lv.drag = -1; }
                        // finger to the left: next page, which slides in from the right
                        int next = (page + (e->dx < 0 ? 1 : -1) + P_COUNT) % P_COUNT;
                        if (page == P_ALARM && aset.active) aset_close(&tm);
                        if (next == P_ALARM) aset_open(page);
                        slide_from = m.screen;
                        slide_dir = e->dx < 0 ? -1 : 1;
                        slide_start = now_us;
                        dots_until = now_us + 2500000;
                        page = next;
                        redraw = true;
                        break;
                    }
                    if (lv.drag >= 0) {
                        lv_commit(lv.drag, night);
                        lv.drag = -1;
                        redraw = true;
                    }
                    if (aset.active && aset.drag_col >= 0) {
                        float fling = -e->vy * 3.2f;  // a quick flick turns the wheel further
                        if (fling > 6) fling = 6;
                        if (fling < -6) fling = -6;
                        if (aset.drag_col == 0) aset.h_target = lroundf(aset.h + fling);
                        else aset.m_target = lroundf(aset.m + fling);
                        aset.drag_col = -1;
                        aset.on = true;  // setting a time means you want the alarm
                        redraw = true;
                    }
                    break;
                }
            }
            int64_t left = until - esp_timer_get_time();
            if (left <= 0) break;
            vTaskDelay(pdMS_TO_TICKS(left > 20000 ? 20 : (left / 1000 + 1)));
        }
    }
}

void app_main(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }
    settings_load();
    reserve_framebuffer();  // before Wi-Fi takes its share of the internal memory
    board_init();
    board_backlight(0);
    mining_init();
    net_start();
    xTaskCreatePinnedToCore(ui_task, "ui", 6144, NULL, 3, NULL, 0);
    mining_start_workers();
    stratum_start();
    ESP_LOGI(TAG, "started, free heap %u", (unsigned)esp_get_free_heap_size());
}
