// Wi-Fi, settings page, captive DNS, clock and weather.
#include "netsvc.h"
#include "settings.h"
#include "blockclock.h"
#include "stats.h"
#include "mining.h"
#include "stratum.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <ctype.h>
#include <time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_http_server.h"
#include "esp_ota_ops.h"
#include "esp_heap_caps.h"
#include "esp_app_format.h"
#include "esp_app_desc.h"
#include "esp_attr.h"
#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include "lwip/sockets.h"
#include "cJSON.h"
#ifdef MINEUR_QEMU
#include "esp_eth.h"
#endif

static const char *TAG = "net";

static volatile bool sta_up, ap_on, time_ok, weather_ok, restart_pending;
static char ip_str[20] = "";
static char ap_ssid[24], ap_pass[12], code[6];
static int w_temp, w_code;
static volatile long long tip_time;
static volatile int preview_pct;
static volatile int64_t preview_until;

bool net_preview_brightness(int *pct)
{
    if (esp_timer_get_time() >= preview_until) return false;
    *pct = preview_pct;
    return true;
}

long long net_tip_time(void) { return tip_time; }
static httpd_handle_t server;
static bool sntp_started, wifi_ready;
static esp_timer_handle_t reconnect_timer;
static int reconnect_tries;
static int64_t boot_us;

bool net_wifi_up(void) { return sta_up; }
const char *net_ip(void) { return ip_str; }
bool net_ap_active(void) { return ap_on; }
const char *net_ap_ssid(void) { return ap_ssid; }
const char *net_ap_pass(void) { return ap_pass; }
const char *net_code(void) { return code; }
bool net_restart_pending(void) { return restart_pending; }

bool net_time_ok(void)
{
    if (!time_ok) {
        time_t now = time(NULL);
        if (now > 1700000000) time_ok = true;
    }
    return time_ok;
}

bool net_weather(int *t, int *c)
{
    if (!weather_ok) return false;
    *t = w_temp;
    *c = w_code;
    return true;
}

// ------------------------------------------------------------ captive DNS

static void dns_task(void *arg)
{
    int s = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(53), .sin_addr.s_addr = htonl(INADDR_ANY) };
    if (s < 0 || bind(s, (struct sockaddr *)&a, sizeof(a)) < 0) {
        ESP_LOGE(TAG, "dns bind failed");
        vTaskDelete(NULL);
    }
    uint8_t buf[512];
    for (;;) {
        struct sockaddr_in from;
        socklen_t fl = sizeof(from);
        int n = recvfrom(s, buf, sizeof(buf) - 16, 0, (struct sockaddr *)&from, &fl);
        if (n < 12 || !ap_on) continue;
        // find the end of the question
        int p = 12;
        while (p < n && buf[p]) p += buf[p] + 1;
        p += 5;
        if (p > n) continue;
        buf[2] = 0x81; buf[3] = 0x80;            // response, no error
        buf[6] = 0; buf[7] = 1;                  // one answer
        buf[8] = buf[9] = buf[10] = buf[11] = 0;
        n = p;
        const uint8_t ans[] = { 0xc0, 0x0c, 0, 1, 0, 1, 0, 0, 0, 30, 0, 4, 192, 168, 4, 1 };
        memcpy(buf + n, ans, sizeof(ans));
        n += sizeof(ans);
        sendto(s, buf, n, 0, (struct sockaddr *)&from, fl);
    }
}

// ------------------------------------------------------------ settings page


static bool code_ok(httpd_req_t *req, const char *given)
{
    if (ap_on) {
        // only devices connected to the ball's own Wi-Fi use the access point address
        int fd = httpd_req_to_sockfd(req);
        struct sockaddr_storage peer;
        socklen_t len = sizeof(peer);
        if (getpeername(fd, (struct sockaddr *)&peer, &len) == 0) {
            uint32_t ip4 = 0;
            if (peer.ss_family == AF_INET) ip4 = ((struct sockaddr_in *)&peer)->sin_addr.s_addr;
#if CONFIG_LWIP_IPV6
            else if (peer.ss_family == AF_INET6) ip4 = ((struct sockaddr_in6 *)&peer)->sin6_addr.un.u32_addr[3];
#endif
            if ((ntohl(ip4) & 0xffffff00) == 0xc0a80400) return true;
        }
    }
    // slow down guessing: five wrong codes lock the page for a minute
    static int wrong;
    static int64_t locked_until;
    int64_t now = esp_timer_get_time();
    if (now < locked_until) return false;
    if (!given || !given[0]) return false;
    if (!strcmp(given, code)) { wrong = 0; return true; }
    if (++wrong >= 5) { wrong = 0; locked_until = now + 60 * 1000000LL; }
    return false;
}

// ---------------------------------------------------------------- settings page and API

extern const uint8_t page_gz_start[] asm("_binary_index_html_gz_start");
extern const uint8_t page_gz_end[] asm("_binary_index_html_gz_end");

// GET /: the page (www/index.html, compressed). It holds no settings itself:
// it reads and writes them through /api/settings, which needs the code.
static esp_err_t h_root(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
    httpd_resp_set_hdr(req, "Cache-Control", "no-cache");
    return httpd_resp_send(req, (const char *)page_gz_start, page_gz_end - page_gz_start);
}



static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

static void parse_time(const char *s, uint8_t *h, uint8_t *m)
{
    int hh, mm;
    if (sscanf(s, "%d:%d", &hh, &mm) == 2) {
        *h = clampi(hh, 0, 23);
        *m = clampi(mm, 0, 59);
    }
}

static void restart_cb(void *arg) { esp_restart(); }

// One setting from the page, as text; values are checked and kept in range.
static void apply_value(settings_t *s, const char *key, const char *v)
{
    if (!strcmp(key, "ssid")) snprintf(s->ssid, sizeof(s->ssid), "%s", v);
    else if (!strcmp(key, "pass")) { if (v[0]) snprintf(s->pass, sizeof(s->pass), "%s", v); }
    else if (!strcmp(key, "address")) {
        // keep only characters used by bitcoin addresses
        char *o = s->address;
        for (const char *p = v; *p && o < s->address + sizeof(s->address) - 1; p++)
            if (isalnum((unsigned char)*p)) *o++ = *p;
        *o = 0;
    } else if (!strcmp(key, "worker")) {
        char *o = s->worker;
        for (const char *p = v; *p && o < s->worker + sizeof(s->worker) - 1; p++)
            if (isalnum((unsigned char)*p) || *p == '-' || *p == '_') *o++ = *p;
        *o = 0;
    }
    else if (!strcmp(key, "host")) { if (v[0]) snprintf(s->pool_host, sizeof(s->pool_host), "%s", v); }
    else if (!strcmp(key, "port")) s->pool_port = clampi(atoi(v), 1, 65535);
    else if (!strcmp(key, "host2")) snprintf(s->pool2_host, sizeof(s->pool2_host), "%s", v);  // empty: no backup
    else if (!strcmp(key, "port2")) s->pool2_port = clampi(atoi(v), 1, 65535);
    else if (!strcmp(key, "city")) snprintf(s->city, sizeof(s->city), "%s", v);
    else if (!strcmp(key, "start")) s->start_screen = atoi(v) ? 1 : 0;
    else if (!strcmp(key, "lang")) s->lang = atoi(v) ? 1 : 0;
    else if (!strcmp(key, "night")) s->night_on = atoi(v) ? 1 : 0;
    else if (!strcmp(key, "nfrom")) parse_time(v, &s->night_from_h, &s->night_from_m);
    else if (!strcmp(key, "nto")) parse_time(v, &s->night_to_h, &s->night_to_m);
    else if (!strcmp(key, "bday")) s->bright_day = clampi(atoi(v), 5, 100);
    else if (!strcmp(key, "bnight")) s->bright_night = clampi(atoi(v), 1, 60);
    else if (!strcmp(key, "alarm")) {
        int d = atoi(v) & 127;
        s->alarm_on = d != 0;
        if (d) s->alarm_days = d;
    }
    else if (!strcmp(key, "atime")) parse_time(v, &s->alarm_h, &s->alarm_m);
    else if (!strcmp(key, "sunrise")) s->sunrise_min = clampi(atoi(v), 0, 30);
    else if (!strcmp(key, "sound")) s->alarm_sound = atoi(v) ? 1 : 0;
    else if (!strcmp(key, "flipx")) s->touch_flip_x = atoi(v) ? 1 : 0;
    else if (!strcmp(key, "flipy")) s->touch_flip_y = atoi(v) ? 1 : 0;
    else if (!strcmp(key, "vol")) s->alarm_volume = clampi(atoi(v), 0, 100);
}

static bool api_code(httpd_req_t *req)
{
    char q[64] = "", given[8] = "";
    if (httpd_req_get_url_query_str(req, q, sizeof(q)) == ESP_OK) httpd_query_key_value(q, "code", given, sizeof(given));
    return code_ok(req, given);
}

static esp_err_t send_json(httpd_req_t *req, cJSON *o)
{
    char *txt = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    if (!txt) return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "json");
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    esp_err_t e = httpd_resp_sendstr(req, txt);
    free(txt);
    return e;
}

static void add_time(cJSON *o, const char *k, int h, int m)
{
    char t[8];
    snprintf(t, sizeof(t), "%02d:%02d", h, m);
    cJSON_AddStringToObject(o, k, t);
}

// GET /api/settings?code=XXXX: every setting except the Wi-Fi password, plus a short state
static esp_err_t h_api_get(httpd_req_t *req)
{
    if (!api_code(req)) return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "code");
    cJSON *o = cJSON_CreateObject();
    cJSON_AddNumberToObject(o, "lang", g_set.lang);
    cJSON_AddStringToObject(o, "ssid", g_set.ssid);
    cJSON_AddStringToObject(o, "address", g_set.address);
    cJSON_AddStringToObject(o, "worker", g_set.worker);
    cJSON_AddStringToObject(o, "host", g_set.pool_host);
    cJSON_AddNumberToObject(o, "port", g_set.pool_port);
    cJSON_AddStringToObject(o, "host2", g_set.pool2_host);
    cJSON_AddNumberToObject(o, "port2", g_set.pool2_port);
    cJSON_AddStringToObject(o, "city", g_set.city);
    cJSON_AddNumberToObject(o, "start", g_set.start_screen);
    cJSON_AddNumberToObject(o, "night", g_set.night_on);
    add_time(o, "nfrom", g_set.night_from_h, g_set.night_from_m);
    add_time(o, "nto", g_set.night_to_h, g_set.night_to_m);
    cJSON_AddNumberToObject(o, "bday", g_set.bright_day);
    cJSON_AddNumberToObject(o, "bnight", g_set.bright_night);
    cJSON_AddNumberToObject(o, "vol", g_set.alarm_volume);
    cJSON_AddNumberToObject(o, "alarm", g_set.alarm_on ? g_set.alarm_days : 0);
    add_time(o, "atime", g_set.alarm_h, g_set.alarm_m);
    cJSON_AddNumberToObject(o, "sunrise", g_set.sunrise_min);
    cJSON_AddNumberToObject(o, "sound", g_set.alarm_sound);
    cJSON_AddNumberToObject(o, "flipx", g_set.touch_flip_x);
    cJSON_AddNumberToObject(o, "flipy", g_set.touch_flip_y);
    cJSON_AddStringToObject(o, "version", esp_app_get_description()->version);
    cJSON_AddBoolToObject(o, "mining", g_pool.state == POOL_MINING);
    cJSON_AddBoolToObject(o, "on_backup", g_pool.active == 1);
    cJSON_AddNumberToObject(o, "accepted", g_pool.accepted);
    cJSON_AddNumberToObject(o, "rejected", g_pool.rejected);
    char best[16];
    snprintf(best, sizeof(best), "%.4g", g_mining.best_diff);
    cJSON_AddStringToObject(o, "best", best);
    return send_json(req, o);
}

// POST /api/settings?code=XXXX, body: JSON object with the settings to change
static esp_err_t h_api_set(httpd_req_t *req)
{
    if (!api_code(req)) return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "code");
    int len = req->content_len;
    if (len <= 0 || len > 3000) return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "size");
    char *body = calloc(1, len + 1);
    if (!body) return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "memory");
    for (int got = 0; got < len;) {
        int r = httpd_req_recv(req, body + got, len - got);
        if (r <= 0) { free(body); return ESP_FAIL; }
        got += r;
    }
    cJSON *in = cJSON_Parse(body);
    free(body);
    if (!cJSON_IsObject(in)) { cJSON_Delete(in); return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "json"); }
    settings_t s = g_set;
    cJSON *it;
    cJSON_ArrayForEach(it, in) {
        char num[24];
        const char *v = NULL;
        if (cJSON_IsString(it)) v = it->valuestring;
        else if (cJSON_IsNumber(it)) { snprintf(num, sizeof(num), "%d", (int)it->valuedouble); v = num; }
        else if (cJSON_IsBool(it)) v = cJSON_IsTrue(it) ? "1" : "0";
        if (v && it->string) apply_value(&s, it->string, v);
    }
    cJSON_Delete(in);
    // only Wi-Fi and mining changes need a restart; the rest applies at once
    bool restart = strcmp(s.ssid, g_set.ssid) || strcmp(s.pass, g_set.pass) || strcmp(s.address, g_set.address) ||
                   strcmp(s.worker, g_set.worker) || strcmp(s.pool_host, g_set.pool_host) || s.pool_port != g_set.pool_port ||
                   strcmp(s.pool2_host, g_set.pool2_host) || s.pool2_port != g_set.pool2_port;
    g_set = s;
    settings_save();
    cJSON *o = cJSON_CreateObject();
    cJSON_AddBoolToObject(o, "ok", true);
    cJSON_AddBoolToObject(o, "restart", restart);
    esp_err_t e = send_json(req, o);
    if (restart) {
        restart_pending = true;
        const esp_timer_create_args_t a = { .callback = restart_cb, .name = "restart" };
        esp_timer_handle_t t;
        if (esp_timer_create(&a, &t) == ESP_OK) esp_timer_start_once(t, 2000000);
    }
    return e;
}

// The settings page tries a brightness (b) or plays the alarm (s) while you choose.
// ---------------------------------------------------------------- firmware update over Wi-Fi

static volatile int ota_pct = -1;
int net_ota_percent(void) { return ota_pct; }


// Reads the rest of an upload before answering: a browser (or curl) that is still
// sending would otherwise see a broken connection instead of the answer.
static void drain_body(httpd_req_t *req)
{
    char sink[512];
    int64_t until = esp_timer_get_time() + 60 * 1000000LL;
    for (int timeouts = 0; esp_timer_get_time() < until;) {
        int r = httpd_req_recv(req, sink, sizeof(sink));
        if (r == HTTPD_SOCK_ERR_TIMEOUT && ++timeouts < 3) continue;
        if (r <= 0) break;
    }
}

static esp_err_t ota_fail(httpd_req_t *req, esp_ota_handle_t h, char *buf, const char *why)
{
    if (h) esp_ota_abort(h);
    free(buf);
    ota_pct = -1;
    mining_hold(false);
    ESP_LOGW(TAG, "update refused: %s", why);
    drain_body(req);
    httpd_resp_set_status(req, "400 Bad Request");
    httpd_resp_set_type(req, "text/plain; charset=utf-8");
    return httpd_resp_sendstr(req, why);
}

// POST /update?code=XXXX, body: the raw .bin of the application (mini-mineur-mise-a-jour.bin).
// Written to the other app slot; the ball restarts on it, and goes back to the
// previous version by itself if the new one does not reach the home Wi-Fi.
static esp_err_t h_update(httpd_req_t *req)
{
    char q[64] = "", given[8] = "";
    if (httpd_req_get_url_query_str(req, q, sizeof(q)) == ESP_OK) httpd_query_key_value(q, "code", given, sizeof(given));
    if (!code_ok(req, given)) {
        drain_body(req);
        return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "code");
    }
    if (ota_pct >= 0) return ota_fail(req, 0, NULL, TR("Une mise à jour est déjà en cours.", "An update is already running."));
    const esp_partition_t *part = esp_ota_get_next_update_partition(NULL);
    int total = req->content_len;
    if (!part) return ota_fail(req, 0, NULL, TR("Cette boule n'a pas de place pour les mises à jour par Wi-Fi : flashe une fois mini-mineur-complet.bin par USB.", "This ball has no room for Wi-Fi updates: flash mini-mineur-complet.bin once over USB."));
    if (total < 1024 || (size_t)total > part->size) return ota_fail(req, 0, NULL, TR("Ce fichier n'a pas la taille d'un firmware.", "This file does not have the size of a firmware."));
    char *buf = malloc(4096);
    if (!buf) return ota_fail(req, 0, NULL, TR("Mémoire pleine, réessaie.", "Memory full, try again."));
    ota_pct = 0;
    mining_hold(true);
    esp_ota_handle_t h = 0;
    int done = 0, timeouts = 0;
    bool checked = false;
    // follow the segment headers as the data flows, to know where the image should end
    uint32_t next_hdr = sizeof(esp_image_header_t);
    int segs_left = 0;
    bool hash_appended = false;
    uint8_t hdr[8];
    while (done < total) {
        // the first block must hold the image header and the app description
        int want = total - done < 4096 ? total - done : 4096;
        int fill = 0;
        while (fill < want) {
            int r = httpd_req_recv(req, buf + fill, want - fill);
            if (r == HTTPD_SOCK_ERR_TIMEOUT && ++timeouts < 6) continue;
            if (r <= 0) return ota_fail(req, h, buf, TR("Connexion perdue pendant l'envoi.", "Connection lost during the upload."));
            fill += r;
            if (checked) break;
        }
        if (!checked) {
            const esp_app_desc_t *d = (const esp_app_desc_t *)(buf + sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t));
            if ((uint8_t)buf[0] != ESP_IMAGE_HEADER_MAGIC || d->magic_word != ESP_APP_DESC_MAGIC_WORD
                || strncmp(d->project_name, esp_app_get_description()->project_name, sizeof(d->project_name)))
                return ota_fail(req, 0, buf, TR("Ce n'est pas un firmware du mini-mineur (prends mini-mineur-mise-a-jour.bin).", "This is not a mini miner firmware (use mini-mineur-mise-a-jour.bin)."));
            if (esp_ota_begin(part, OTA_WITH_SEQUENTIAL_WRITES, &h) != ESP_OK)
                return ota_fail(req, 0, buf, TR("Écriture impossible, réessaie.", "Cannot write, try again."));
            ESP_LOGI(TAG, "update to %.32s, %d bytes, into %s", d->version, total, part->label);
            const esp_image_header_t *ih = (const esp_image_header_t *)buf;
            segs_left = ih->segment_count;
            hash_appended = ih->hash_appended;
            checked = true;
        }
        for (uint32_t a = next_hdr > (uint32_t)done ? next_hdr : (uint32_t)done;
             segs_left > 0 && a < (uint32_t)(done + fill) && a < next_hdr + 8; a++) {
            hdr[a - next_hdr] = (uint8_t)buf[a - done];
            if (a == next_hdr + 7) {
                uint32_t len = hdr[4] | hdr[5] << 8 | hdr[6] << 16 | (uint32_t)hdr[7] << 24;
                next_hdr += 8 + len;
                segs_left--;
                a = next_hdr - 1;  // jump to the next header
            }
        }
        if (esp_ota_write(h, buf, fill) != ESP_OK) return ota_fail(req, h, buf, TR("Écriture impossible, réessaie.", "Cannot write, try again."));
        done += fill;
        ota_pct = (int)((int64_t)done * 99 / total);
    }
    free(buf);
    uint32_t expected = ((next_hdr + 16) & ~15u) + (hash_appended ? 32 : 0);
    if (segs_left > 0 || (uint32_t)total < expected) {
        esp_ota_abort(h);
        ota_pct = -1;
        mining_hold(false);
        ESP_LOGW(TAG, "update incomplete: %d of %lu bytes", total, (unsigned long)expected);
        httpd_resp_set_status(req, "400 Bad Request");
        httpd_resp_set_type(req, "text/plain; charset=utf-8");
        return httpd_resp_sendstr(req, TR("Fichier incomplet : télécharge-le à nouveau.", "Incomplete file: download it again."));
    }
    esp_err_t e = esp_ota_end(h);
    if (e != ESP_OK) {
        ota_pct = -1;
        mining_hold(false);
        httpd_resp_set_status(req, "400 Bad Request");
        httpd_resp_set_type(req, "text/plain; charset=utf-8");
        return httpd_resp_sendstr(req, e == ESP_ERR_OTA_VALIDATE_FAILED ? TR("Fichier abîmé : télécharge-le à nouveau.", "Damaged file: download it again.")
                                                                         : TR("Vérification impossible, réessaie.", "Cannot check it, try again."));
    }
    if (esp_ota_set_boot_partition(part) != ESP_OK) {
        ota_pct = -1;
        mining_hold(false);
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "boot");
    }
    ota_pct = 100;
    ESP_LOGI(TAG, "update written, restarting");
    httpd_resp_set_type(req, "text/plain; charset=utf-8");
    httpd_resp_sendstr(req, "ok");
    static esp_timer_handle_t t;
    const esp_timer_create_args_t a = { .callback = restart_cb, .name = "restart" };
    if (!t) esp_timer_create(&a, &t);
    esp_timer_start_once(t, 1500000);
    return ESP_OK;
}

// GET /screen?code=XXXX: the picture on the glass, 240 x 240 RGB565 little endian
// (115 200 bytes), read straight from the frame buffer.
static esp_err_t h_screen(httpd_req_t *req)
{
    extern const uint16_t *app_framebuffer(void);
    char q[64] = "", given[8] = "";
    if (httpd_req_get_url_query_str(req, q, sizeof(q)) == ESP_OK) httpd_query_key_value(q, "code", given, sizeof(given));
    if (!code_ok(req, given)) return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "code");
    const uint16_t *fb = app_framebuffer();
    if (!fb) return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "no screen");
    httpd_resp_set_type(req, "application/octet-stream");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    for (int y = 0; y < 240; y += 20)
        if (httpd_resp_send_chunk(req, (const char *)(fb + y * 240), 240 * 20 * 2) != ESP_OK) return ESP_FAIL;
    return httpd_resp_send_chunk(req, NULL, 0);
}

static esp_err_t h_preview(httpd_req_t *req)
{
    char q[64] = "", given[8] = "", val[8] = "";
    if (httpd_req_get_url_query_str(req, q, sizeof(q)) == ESP_OK) httpd_query_key_value(q, "code", given, sizeof(given));
    if (!code_ok(req, given)) return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "code");
    if (httpd_query_key_value(q, "b", val, sizeof(val)) == ESP_OK) {
        preview_pct = clampi(atoi(val), 1, 100);
        preview_until = esp_timer_get_time() + 4000000;
    }
    if (httpd_query_key_value(q, "s", val, sizeof(val)) == ESP_OK) {
        extern void board_audio_test(int volume, int ms);
        board_audio_test(clampi(atoi(val), 0, 100), 3500);
    }
    return httpd_resp_sendstr(req, "ok");
}

static esp_err_t h_status(httpd_req_t *req)
{
    char out[1700];
    extern bool app_fb_internal(void);
    extern int ui_pile_count(void), ui_pile_target(void);
    extern uint32_t bc_blocks(void), bc_height(void);
    extern const char *bc_source(void);
    snprintf(out, sizeof(out),
             "{\"version\":\"%s\",\"slot\":\"%s\",\"hashrate_khs\":%.1f,\"pool_connected\":%s,\"pool_in_use\":\"%s\",\"pool_switches\":%lu,\"good_calculations\":%lu,\"shares_found\":%lu,\"accepted\":%lu,\"rejected\":%lu,"
             "\"best_difficulty\":%.6g,\"pool_difficulty\":%.6g,\"hardware_sha\":%s,\"hw_loop\":\"%s\",\"hw_khs\":%.1f,\"sw_khs\":%.1f,\"bench_fast\":%.1f,\"bench_pipelined\":%.1f,\"bench_assembly\":%.1f,\"bench_quiet\":%.1f,\"hw_errors\":%lu,\"screen_ms\":%.1f,\"screen_core0_pct\":%.0f,\"render_ms\":%.2f,\"copy_ms\":%.2f,\"picture_internal\":%s,\"free_internal\":%u,\"min_free_internal\":%u,\"largest_internal\":%u,\"cpu\":\"%s\",\"uptime_s\":%lld,\"block_age_s\":%d,\"blocks_seen\":%lu,\"block_height\":%lu,\"block_source\":\"%s\",\"pile\":%d,\"pile_target\":%d,\"tip_time\":%lld}",
             esp_app_get_description()->version, esp_ota_get_running_partition()->label, app_hashrate_khs(), g_pool.state == POOL_MINING ? "true" : "false",
             g_pool.active ? "backup" : "main", (unsigned long)g_pool.switches, (unsigned long)g_mining.nice_found, (unsigned long)g_mining.shares_found,
             (unsigned long)g_pool.accepted, (unsigned long)g_pool.rejected, g_mining.best_diff, mining_difficulty(),
             g_mining.hw_ok ? "true" : "false",
             g_mining.hw_quiet ? "assembly-quiet" : g_mining.hw_asm ? "assembly" : g_mining.hw_pipe ? "pipelined" : g_mining.hw_fast ? "fast" : g_mining.hw_ok ? "full" : "software",
             app_hw_khs(), app_sw_khs(), g_mining.bench_fast, g_mining.bench_pipe, g_mining.bench_asm, g_mining.bench_quiet,
             (unsigned long)g_mining.hw_errors, app_ui_ms(), app_ui_load() * 100, app_render_ms(), app_copy_ms(), app_fb_internal() ? "true" : "false",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL), (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL), app_cpu_profile(),
             (long long)((esp_timer_get_time() - boot_us) / 1000000), app_block_age_s(),
             (unsigned long)bc_blocks(), (unsigned long)bc_height(), bc_source(), ui_pile_count(), ui_pile_target(), (long long)tip_time);
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, out);
}

static esp_err_t h_redirect(httpd_req_t *req, httpd_err_code_t err)
{
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", "http://192.168.4.1/");
    httpd_resp_send(req, NULL, 0);
    return ESP_OK;
}

static void start_server(void)
{
    if (server) return;
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.stack_size = 8192;
    cfg.max_uri_handlers = 10;
    cfg.recv_wait_timeout = 10;
    cfg.core_id = 0;
    cfg.lru_purge_enable = true;
    cfg.max_open_sockets = 3;
    if (httpd_start(&server, &cfg) != ESP_OK) return;
    const httpd_uri_t root = { .uri = "/", .method = HTTP_GET, .handler = h_root };
    const httpd_uri_t api_get = { .uri = "/api/settings", .method = HTTP_GET, .handler = h_api_get };
    const httpd_uri_t api_set = { .uri = "/api/settings", .method = HTTP_POST, .handler = h_api_set };
    const httpd_uri_t status = { .uri = "/status", .method = HTTP_GET, .handler = h_status };
    const httpd_uri_t preview = { .uri = "/preview", .method = HTTP_GET, .handler = h_preview };
    const httpd_uri_t update = { .uri = "/update", .method = HTTP_POST, .handler = h_update };
    httpd_register_uri_handler(server, &update);
    const httpd_uri_t screen = { .uri = "/screen", .method = HTTP_GET, .handler = h_screen };
    httpd_register_uri_handler(server, &screen);
    httpd_register_uri_handler(server, &preview);
    httpd_register_uri_handler(server, &root);
    httpd_register_uri_handler(server, &api_get);
    httpd_register_uri_handler(server, &api_set);
    httpd_register_uri_handler(server, &status);
    httpd_register_err_handler(server, HTTPD_404_NOT_FOUND, h_redirect);
}

// ------------------------------------------------------------ Wi-Fi

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        if (g_set.ssid[0]) esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        sta_up = false;
        ip_str[0] = 0;
        if (g_set.ssid[0] && reconnect_timer) {
            // back off so the scans do not disturb the settings access point
            int s = ap_on ? 30 : (reconnect_tries < 5 ? 1 << reconnect_tries : 30);
            reconnect_tries++;
            esp_timer_stop(reconnect_timer);
            esp_timer_start_once(reconnect_timer, (uint64_t)s * 1000000ULL);
        }
    } else if (base == IP_EVENT && (id == IP_EVENT_STA_GOT_IP || id == IP_EVENT_ETH_GOT_IP)) {
        ip_event_got_ip_t *e = (ip_event_got_ip_t *)data;
        snprintf(ip_str, sizeof(ip_str), IPSTR, IP2STR(&e->ip_info.ip));
        sta_up = true;
        reconnect_tries = 0;
        ESP_LOGI(TAG, "got ip %s", ip_str);
        if (!sntp_started) {
            esp_sntp_config_t sc = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
            esp_netif_sntp_init(&sc);
            sntp_started = true;
        }
        start_server();
    }
}

void net_start_ap(void)
{
    if (ap_on || !wifi_ready) return;
    wifi_config_t ap = { 0 };
    strcpy((char *)ap.ap.ssid, ap_ssid);
    ap.ap.ssid_len = strlen(ap_ssid);
    strcpy((char *)ap.ap.password, ap_pass);
    ap.ap.channel = 1;
    ap.ap.max_connection = 3;
    ap.ap.authmode = WIFI_AUTH_WPA2_PSK;
    if (esp_wifi_set_mode(WIFI_MODE_APSTA) != ESP_OK || esp_wifi_set_config(WIFI_IF_AP, &ap) != ESP_OK) {
        ESP_LOGE(TAG, "access point failed");
        return;
    }
    ap_on = true;
    start_server();
    static bool dns = false;
    if (!dns) {
        xTaskCreatePinnedToCore(dns_task, "dns", 3072, NULL, 3, NULL, 0);
        dns = true;
    }
    ESP_LOGI(TAG, "access point %s", ap_ssid);
}

bool net_stop_ap_if_idle(void)
{
    if (!ap_on) return true;
    wifi_sta_list_t list;
    if (esp_wifi_ap_get_sta_list(&list) == ESP_OK && list.num > 0) return false;
    if (esp_wifi_set_mode(WIFI_MODE_STA) != ESP_OK) return false;
    ap_on = false;
    ESP_LOGI(TAG, "access point closed");
    return true;
}

// ------------------------------------------------------------ weather

static int http_get(const char *url, char *buf, int max)
{
    esp_http_client_config_t c = { .url = url, .crt_bundle_attach = esp_crt_bundle_attach, .timeout_ms = 10000 };
    esp_http_client_handle_t h = esp_http_client_init(&c);
    if (!h) return -1;
    int total = -1;
    if (esp_http_client_open(h, 0) == ESP_OK) {
        esp_http_client_fetch_headers(h);
        if (esp_http_client_get_status_code(h) == 200) {
            total = 0;
            int r;
            while (total < max - 1 && (r = esp_http_client_read(h, buf + total, max - 1 - total)) > 0) total += r;
            buf[total] = 0;
        }
    }
    esp_http_client_cleanup(h);
    return total;
}

static void url_encode(const char *in, char *out, size_t max)
{
    size_t o = 0;
    for (; *in && o + 4 < max; in++) {
        unsigned char c = *in;
        if (isalnum(c) || c == '-' || c == '_' || c == '.') out[o++] = c;
        else o += snprintf(out + o, max - o, "%%%02X", c);
    }
    out[o] = 0;
}

static void weather_task(void *arg)
{
    char *buf = malloc(6000);
    char url[300], enc[150];
    int64_t next_tip_us = 0, next_weather_us = 0;
    long tip_height = 0;
    static char city_tried[sizeof(g_set.city)];
    for (;;) {
        if (!sta_up) {
            vTaskDelay(pdMS_TO_TICKS(5000));
            continue;
        }
        // latest block from mempool.space every 3 minutes: gives the pile its start
        // time after boot, and catches a block the pool connection missed
        int64_t tnow = esp_timer_get_time();
        if (tnow >= next_tip_us && net_time_ok()) {
            next_tip_us = tnow + 180 * 1000000LL;
            if (http_get("https://mempool.space/api/blocks/tip/height", buf, 6000) > 0) {
                long hgt = strtol(buf, NULL, 10);
                if (hgt > 0 && (hgt != tip_height || bc_age_s(tnow) < 0)
                    && http_get("https://mempool.space/api/blocks/tip/hash", buf, 6000) >= 64) {
                    char hash[65];
                    memcpy(hash, buf, 64);
                    hash[64] = 0;
                    snprintf(url, sizeof(url), "https://mempool.space/api/block/%s", hash);
                    if (http_get(url, buf, 6000) > 0) {
                        cJSON *r = cJSON_Parse(buf);
                        cJSON *ts = cJSON_GetObjectItem(r, "timestamp"), *hh = cJSON_GetObjectItem(r, "height");
                        if (cJSON_IsNumber(ts) && cJSON_IsNumber(hh)) {
                            tip_time = (long long)ts->valuedouble;
                            tip_height = hh->valueint;
                            bc_net_tip((uint32_t)tip_height, tip_time, (int64_t)time(NULL), esp_timer_get_time());
                            ESP_LOGI(TAG, "block %ld at %lld", tip_height, tip_time);
                        }
                        cJSON_Delete(r);
                    }
                }
            }
        }
        // weather every 15 minutes, at once when the city was just changed
        bool city_new = strcmp(g_set.city, city_tried) != 0;
        if ((esp_timer_get_time() < next_weather_us && !city_new) || !g_set.city[0]) {
            vTaskDelay(pdMS_TO_TICKS(5000));
            continue;
        }
        snprintf(city_tried, sizeof(city_tried), "%s", g_set.city);
        if (strcmp(g_set.geo_city, g_set.city)) {
            url_encode(g_set.city, enc, sizeof(enc));
            snprintf(url, sizeof(url), "https://geocoding-api.open-meteo.com/v1/search?name=%s&count=1&language=fr&format=json", enc);
            if (http_get(url, buf, 6000) > 0) {
                cJSON *r = cJSON_Parse(buf);
                cJSON *first = cJSON_GetArrayItem(cJSON_GetObjectItem(r, "results"), 0);
                cJSON *la = cJSON_GetObjectItem(first, "latitude"), *lo = cJSON_GetObjectItem(first, "longitude");
                if (cJSON_IsNumber(la) && cJSON_IsNumber(lo)) {
                    g_set.lat = la->valuedouble;
                    g_set.lon = lo->valuedouble;
                    strcpy(g_set.geo_city, g_set.city);
                    settings_save();
                    ESP_LOGI(TAG, "%s: %.3f %.3f", g_set.city, g_set.lat, g_set.lon);
                }
                cJSON_Delete(r);
            }
        }
        int wait_s = 60;
        if (!strcmp(g_set.geo_city, g_set.city)) {
            snprintf(url, sizeof(url), "https://api.open-meteo.com/v1/forecast?latitude=%.4f&longitude=%.4f"
                     "&current=temperature_2m,weather_code&timezone=auto", g_set.lat, g_set.lon);
            if (http_get(url, buf, 6000) > 0) {
                cJSON *r = cJSON_Parse(buf);
                cJSON *cur = cJSON_GetObjectItem(r, "current");
                cJSON *t = cJSON_GetObjectItem(cur, "temperature_2m"), *c = cJSON_GetObjectItem(cur, "weather_code");
                if (cJSON_IsNumber(t) && cJSON_IsNumber(c)) {
                    double tv = t->valuedouble;
                    w_temp = (int)(tv < 0 ? tv - 0.5 : tv + 0.5);
                    w_code = c->valueint;
                    weather_ok = true;
                    wait_s = 15 * 60;
                }
                cJSON_Delete(r);
            }
        }
        next_weather_us = esp_timer_get_time() + wait_s * 1000000LL;
    }
}

static void retry_connect(void *arg) { esp_wifi_connect(); }

void net_start(void)
{
    boot_us = esp_timer_get_time();
    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    snprintf(ap_ssid, sizeof(ap_ssid), "MiniMineur-%02X%02X", mac[4], mac[5]);
    static const char alphabet[] = "abcdefghjkmnpqrstuvwxyz23456789";  // no look-alike characters
    for (int i = 0; i < 10; i++) ap_pass[i] = alphabet[esp_random() % (sizeof(alphabet) - 1)];
    ap_pass[10] = 0;
    // the settings code stays the same across software restarts (update, new
    // settings) so an open settings page keeps working; a new one at power-up
    static RTC_NOINIT_ATTR char rtc_code[8];
    static RTC_NOINIT_ATTR uint32_t rtc_code_magic;
    bool keep = esp_reset_reason() == ESP_RST_SW && rtc_code_magic == 0x434f4445 && strlen(rtc_code) == 4;
    for (int i = 0; keep && i < 4; i++) keep = rtc_code[i] >= '0' && rtc_code[i] <= '9';
    if (keep) memcpy(code, rtc_code, 5);
    else snprintf(code, sizeof(code), "%04lu", (unsigned long)(esp_random() % 10000UL));
    memcpy(rtc_code, code, 5);
    rtc_code_magic = 0x434f4445;
#ifdef MINEUR_QEMU
    ESP_LOGI(TAG, "settings code %s", code);  // the emulator has no screen to show it
#endif
    setenv("TZ", "CET-1CEST,M3.5.0,M10.5.0/3", 1);
    tzset();

    esp_netif_init();
    esp_event_loop_create_default();
#ifdef MINEUR_QEMU
    // emulator: no radio, use the emulated Ethernet adapter instead
    esp_event_handler_register(IP_EVENT, IP_EVENT_ETH_GOT_IP, on_event, NULL);
    esp_netif_config_t ncfg = ESP_NETIF_DEFAULT_ETH();
    esp_netif_t *netif = esp_netif_new(&ncfg);
    eth_mac_config_t macc = ETH_MAC_DEFAULT_CONFIG();
    eth_phy_config_t phyc = ETH_PHY_DEFAULT_CONFIG();
    phyc.autonego_timeout_ms = 100;
    esp_eth_mac_t *emac = esp_eth_mac_new_openeth(&macc);
    esp_eth_phy_t *phy = esp_eth_phy_new_dp83848(&phyc);
    esp_eth_config_t ecfg = ETH_DEFAULT_CONFIG(emac, phy);
    esp_eth_handle_t eth;
    ESP_ERROR_CHECK(esp_eth_driver_install(&ecfg, &eth));
    esp_netif_attach(netif, esp_eth_new_netif_glue(eth));
    esp_eth_start(eth);
    xTaskCreatePinnedToCore(weather_task, "weather", 8192, NULL, 2, NULL, 0);
    return;
#endif
    esp_netif_create_default_wifi_sta();
    esp_netif_create_default_wifi_ap();
    wifi_init_config_t wc = WIFI_INIT_CONFIG_DEFAULT();
    esp_wifi_init(&wc);
    esp_wifi_set_storage(WIFI_STORAGE_RAM);
    esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL);
    esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, NULL);
    wifi_config_t sta = { 0 };
    strncpy((char *)sta.sta.ssid, g_set.ssid, sizeof(sta.sta.ssid));
    strncpy((char *)sta.sta.password, g_set.pass, sizeof(sta.sta.password));
    sta.sta.threshold.authmode = g_set.pass[0] ? WIFI_AUTH_WPA_PSK : WIFI_AUTH_OPEN;
    esp_wifi_set_mode(WIFI_MODE_STA);
    esp_wifi_set_config(WIFI_IF_STA, &sta);
    const esp_timer_create_args_t rt = { .callback = retry_connect, .name = "wifi_retry" };
    esp_timer_create(&rt, &reconnect_timer);
    esp_wifi_start();
    esp_wifi_set_ps(WIFI_PS_MIN_MODEM);
    wifi_ready = true;
    if (!settings_configured()) net_start_ap();
    xTaskCreatePinnedToCore(weather_task, "weather", 8192, NULL, 2, NULL, 0);
}

// ---------------------------------------------------------------- housekeeping called by the screen loop

// After an update over Wi-Fi: the new version is kept once it reaches the home
// Wi-Fi (so the next update can come the same way); if it has not after
// 5 minutes, the ball goes back to the previous version.
void net_update_guard(int64_t now_us)
{
    static int state;  // 0 not checked, 1 new version on trial, 2 settled
    if (state == 0) {
        esp_ota_img_states_t st;
        bool pending = esp_ota_get_state_partition(esp_ota_get_running_partition(), &st) == ESP_OK
                       && st == ESP_OTA_IMG_PENDING_VERIFY;
        state = pending ? 1 : 2;
    }
    if (state != 1) return;
    if (net_wifi_up() && now_us > 15000000) {
        esp_ota_mark_app_valid_cancel_rollback();
        state = 2;
        ESP_LOGI(TAG, "new version %s kept", esp_app_get_description()->version);
    } else if (now_us > 300000000) {
        ESP_LOGE(TAG, "new version cannot reach the Wi-Fi, going back to the previous one");
        esp_ota_mark_app_invalid_rollback_and_reboot();
    }
}

// The settings access point opens after 90 s without the home Wi-Fi, and
// closes again a minute after the home Wi-Fi is back.
void net_ap_auto(int64_t now_us, bool wifi_ok)
{
    static int64_t down_since, up_since;
    static bool opened;
    if (!settings_configured()) return;
    if (!wifi_ok) {
        up_since = 0;
        if (!down_since) down_since = now_us;
        if (!net_ap_active() && now_us - down_since > 90 * 1000000LL) { net_start_ap(); opened = true; }
    } else {
        down_since = 0;
        if (!up_since) up_since = now_us;
        if (opened && net_ap_active() && now_us - up_since > 60 * 1000000LL && net_stop_ap_if_idle()) opened = false;
    }
}
