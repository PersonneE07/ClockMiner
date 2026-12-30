#include "settings.h"
#include "mining.h"
#include <string.h>
#include <stddef.h>
#include "nvs_flash.h"
#include "nvs.h"
#include "esp_log.h"

settings_t g_set;

#define SETTINGS_VERSION 2

void settings_defaults(settings_t *s)
{
    memset(s, 0, sizeof(*s));
    strcpy(s->pool_host, "public-pool.io");
    s->pool_port = 3333;
    strcpy(s->worker, "boule");
    strcpy(s->city, "Paris");
    strcpy(s->pool2_host, "solo.ckpool.org");  // used while the main pool does not answer
    s->pool2_port = 3333;
    s->alarm_h = 7; s->alarm_m = 0;
    s->alarm_days = 0x1f;  // Monday to Friday
    s->alarm_sound = 1;
    s->sunrise_min = 10;
    s->night_on = 1;
    s->night_from_h = 22; s->night_from_m = 30;
    s->night_to_h = 6; s->night_to_m = 30;
    s->bright_day = 70;
    s->bright_night = 10;
    s->alarm_volume = 60;
    s->lang = 1;  // English first; French is one setting away
#ifdef MINEUR_QEMU
    strcpy(s->ssid, "emulateur");
    strcpy(s->address, "bc1qemulateurtest0000000000000000000000");
    strcpy(s->pool_host, "10.0.2.2");
    strcpy(s->pool2_host, "10.0.2.2");
    s->pool2_port = 3334;
#endif
}

void settings_load(void)
{
    settings_defaults(&g_set);
    nvs_handle_t h;
    if (nvs_open("mineur", NVS_READONLY, &h) != ESP_OK) return;
    uint8_t ver = 0;
    size_t len = 0;
    // fields added later sit at the end: an older, shorter record keeps their defaults
    if (nvs_get_u8(h, "ver", &ver) == ESP_OK && ver == SETTINGS_VERSION &&
        nvs_get_blob(h, "set", NULL, &len) == ESP_OK && len > 0 && len <= sizeof(settings_t)) {
        settings_t tmp = g_set;
        if (nvs_get_blob(h, "set", &tmp, &len) == ESP_OK) {
            g_set = tmp;
            g_set.ssid[32] = g_set.pass[64] = g_set.address[99] = 0;
            if (g_set.alarm_volume > 100) g_set.alarm_volume = 60;
            if (g_set.lang > 1) g_set.lang = 0;
            // a record saved before the backup pool existed ends in padding bytes that
            // now fall inside pool2_host: give the backup pool its default instead
            if (len < offsetof(settings_t, pool2_port) + sizeof(g_set.pool2_port)) {
                settings_t d;
                settings_defaults(&d);
                memcpy(g_set.pool2_host, d.pool2_host, sizeof(g_set.pool2_host));
                g_set.pool2_port = d.pool2_port;
            }
        }
    }
    nvs_close(h);
}

void settings_save(void)
{
    // flash writing never overlaps a hardware hashing batch
    bool held = mining_held();
    if (!held) mining_hold(true);
    nvs_handle_t h;
    if (nvs_open("mineur", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_u8(h, "ver", SETTINGS_VERSION);
        nvs_set_blob(h, "set", &g_set, sizeof(g_set));
        nvs_commit(h);
        nvs_close(h);
    }
    if (!held) mining_hold(false);
}

bool settings_configured(void)
{
    return g_set.ssid[0] && g_set.address[0];
}

// ---------------------------------------------------------------- background saving

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"

static SemaphoreHandle_t save_req;

static void save_task(void *arg)
{
    for (;;) {
        xSemaphoreTake(save_req, portMAX_DELAY);
        vTaskDelay(pdMS_TO_TICKS(150));       // several changes in a row: one write
        xSemaphoreTake(save_req, 0);
        settings_save();
    }
}

void settings_save_later(void)
{
    if (!save_req) {
        save_req = xSemaphoreCreateBinary();
        if (!save_req || xTaskCreatePinnedToCore(save_task, "save", 3072, NULL, 1, NULL, 0) != pdPASS) {
            settings_save();
            return;
        }
    }
    xSemaphoreGive(save_req);
}
