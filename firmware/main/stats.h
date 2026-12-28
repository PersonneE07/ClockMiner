#pragma once
// Measurements shown in /status: hash rates, screen timings, CPU share per task.
#include <stdint.h>

void stats_tick(void);   // call often; works once a second (rates) and every 5 s (CPU)
void stats_frame(int64_t render_us, int64_t copy_us, int64_t total_us);
void stats_block_age(int age_s);

float app_hashrate_khs(void);
float app_hw_khs(void);
float app_sw_khs(void);
float app_ui_ms(void);
float app_ui_load(void);
float app_render_ms(void);
float app_copy_ms(void);
int app_block_age_s(void);
const char *app_cpu_profile(void);
