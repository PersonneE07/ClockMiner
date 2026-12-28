#pragma once
#include <stdbool.h>
#include <stdint.h>

void net_start(void);
bool net_wifi_up(void);
const char *net_ip(void);
// Settings access point (also started automatically when Wi-Fi is missing).
void net_start_ap(void);
// Closes the access point if no phone is connected to it. Returns true if closed.
bool net_stop_ap_if_idle(void);
bool net_ap_active(void);
const char *net_ap_ssid(void);
const char *net_ap_pass(void);
// Code to type on the settings page when it is opened over the home network.
const char *net_code(void);
bool net_time_ok(void);
bool net_weather(int *temp, int *code);
// Unix time of the latest Bitcoin block (from mempool.space), 0 if unknown.
long long net_tip_time(void);
// Progress of a firmware update received over Wi-Fi, 0..100, -1 when none.
int net_ota_percent(void);
// Set by the settings page when new settings were saved (device restarts).
bool net_restart_pending(void);
// Brightness being tried on the settings page (for a few seconds), false if none.
bool net_preview_brightness(int *pct);

// Housekeeping called by the screen loop: keep or roll back a new version,
// open or close the settings access point when the home Wi-Fi is missing.
void net_update_guard(int64_t now_us);
void net_ap_auto(int64_t now_us, bool wifi_ok);
