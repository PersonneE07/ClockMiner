#include "stats.h"
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "mining.h"
#include "stratum.h"

static const char *TAG = "app";

static volatile float hashrate_khs;
static float hw_khs, sw_khs, ui_ms, ui_load, render_ms, copy_ms;
static int64_t ui_busy_us;
static volatile int block_age;
static char cpu_str[320];

float app_hashrate_khs(void) { return hashrate_khs; }
float app_hw_khs(void) { return hw_khs; }
float app_sw_khs(void) { return sw_khs; }
float app_ui_ms(void) { return ui_ms; }
float app_ui_load(void) { return ui_load; }
float app_render_ms(void) { return render_ms; }
float app_copy_ms(void) { return copy_ms; }
int app_block_age_s(void) { return block_age; }
const char *app_cpu_profile(void) { return cpu_str; }
void stats_block_age(int age_s) { block_age = age_s; }

static float smooth(float old, float v, float k) { return old == 0 ? v : old * (1 - k) + v * k; }

void stats_frame(int64_t render_us, int64_t copy_us, int64_t total_us)
{
    render_ms = smooth(render_ms, render_us / 1000.0f, 0.05f);
    copy_ms = smooth(copy_ms, copy_us / 1000.0f, 0.05f);
    ui_ms = smooth(ui_ms, total_us / 1000.0f, 0.05f);
    ui_busy_us += total_us;
}

// CPU share of each task over the last 5 seconds, in % of one core
static void cpu_profile_update(void)
{
#if CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS
    static TaskHandle_t prev_h[40];
    static configRUN_TIME_COUNTER_TYPE prev_c[40];
    static int prev_n;
    static int64_t prev_t;
    static TaskStatus_t st[40];
    int64_t now = esp_timer_get_time();
    if (now - prev_t < 5000000) return;
    int n = uxTaskGetSystemState(st, 40, NULL);
    if (prev_t) {
        int order[40];
        float pct[40], sum = 0;
        for (int i = 0; i < n; i++) {
            configRUN_TIME_COUNTER_TYPE before = 0;
            for (int j = 0; j < prev_n; j++) if (prev_h[j] == st[i].xHandle) before = prev_c[j];
            pct[i] = (float)(configRUN_TIME_COUNTER_TYPE)(st[i].ulRunTimeCounter - before);
            sum += pct[i];
            order[i] = i;
        }
        // all tasks together (idle ones included) fill both cores: 200 %
        for (int i = 0; i < n; i++) pct[i] = sum > 0 ? pct[i] * 100.0f * portNUM_PROCESSORS / sum : 0;
        for (int i = 0; i < n; i++)  // busiest first
            for (int j = i + 1; j < n; j++)
                if (pct[order[j]] > pct[order[i]]) { int t = order[i]; order[i] = order[j]; order[j] = t; }
        int len = 0;
        cpu_str[0] = 0;
        for (int k = 0; k < n && len < (int)sizeof(cpu_str) - 24; k++) {
            int i = order[k];
            if (pct[i] < 0.5f) break;
            len += snprintf(cpu_str + len, sizeof(cpu_str) - len, "%s%s %.0f", k ? ", " : "", st[i].pcTaskName, pct[i]);
        }
    }
    prev_n = n;
    for (int i = 0; i < n; i++) { prev_h[i] = st[i].xHandle; prev_c[i] = st[i].ulRunTimeCounter; }
    prev_t = now;
#endif
}

void stats_tick(void)
{
    cpu_profile_update();
    static uint32_t last_count, last_hw, last_sw;
    static int64_t last_busy, last_t;
    int64_t now = esp_timer_get_time();
    if (now - last_t < 1000000) return;
    uint32_t c = mining_hash_counter(), hw = mining_hw_counter(), sw = mining_sw_counter();
    if (last_t) {
        float dt = (now - last_t) / 1e6f;
        float rate = (uint32_t)(c - last_count) / dt / 1000.0f;
        hashrate_khs = smooth(hashrate_khs, rate, 0.2f);
        hw_khs = smooth(hw_khs, (uint32_t)(hw - last_hw) / dt / 1000.0f, 0.2f);
        sw_khs = smooth(sw_khs, (uint32_t)(sw - last_sw) / dt / 1000.0f, 0.2f);
        ui_load = smooth(ui_load, (ui_busy_us - last_busy) / (float)(now - last_t), 0.2f);
        if (g_pool.state != POOL_MINING && rate == 0) hashrate_khs = 0;
    }
    last_count = c;
    last_hw = hw;
    last_sw = sw;
    last_busy = ui_busy_us;
    last_t = now;
    static int n;
    if (++n % 10 == 0)
        ESP_LOGI(TAG, "%.1f kH/s, pool %d, shares found %lu (accepted %lu, rejected %lu), candidates %lu, hw %s, errors %lu, "
                 "free internal %u (largest %u)",
                 hashrate_khs, g_pool.state, (unsigned long)g_mining.shares_found, (unsigned long)g_pool.accepted,
                 (unsigned long)g_pool.rejected, (unsigned long)g_mining.candidates, g_mining.hw_ok ? "on" : "off",
                 (unsigned long)g_mining.hw_errors, (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
}
