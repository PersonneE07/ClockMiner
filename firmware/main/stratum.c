// Stratum v1 client (plain TCP, line-delimited JSON).
#include "stratum.h"
#include "stratum_job.h"
#include "blockclock.h"
#include "mining.h"
#include "settings.h"
#include "netsvc.h"
#include <string.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "lwip/sockets.h"
#include "lwip/netdb.h"
#include "cJSON.h"

static const char *TAG = "stratum";

#define RX_BUF 16384
#define SUGGESTED_DIFF 0.0003
#ifdef MINEUR_QEMU
#define PROBE_US (30 * 1000000LL)   // check the main pool every 30 s in the emulator test
#else
#define PROBE_US (300 * 1000000LL)  // every 5 minutes on the ball
#endif

pool_status_t g_pool;
static volatile bool restart_req;
static stratum_job_t *job;

void stratum_restart(void) { restart_req = true; }

static int pool_connect(const char *host, uint16_t port)
{
    struct addrinfo hints = { .ai_family = AF_INET, .ai_socktype = SOCK_STREAM };
    struct addrinfo *res = NULL;
    char ps[8];
    snprintf(ps, sizeof(ps), "%u", port);
    if (getaddrinfo(host, ps, &hints, &res) != 0 || !res) return -1;
    int s = socket(res->ai_family, res->ai_socktype, 0);
    if (s < 0) { freeaddrinfo(res); return -1; }
    struct timeval tv = { .tv_sec = 10 };
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    if (connect(s, res->ai_addr, res->ai_addrlen) != 0) {
        close(s);
        freeaddrinfo(res);
        return -1;
    }
    freeaddrinfo(res);
    int one = 1;
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    setsockopt(s, SOL_SOCKET, SO_KEEPALIVE, &one, sizeof(one));
    return s;
}

// Can a TCP connection to the pool be opened within timeout_ms? Used while on
// the backup pool to see whether the main pool is back.
static bool pool_reachable(const char *host, uint16_t port, int timeout_ms)
{
    struct addrinfo hints = { .ai_family = AF_INET, .ai_socktype = SOCK_STREAM };
    struct addrinfo *res = NULL;
    char ps[8];
    snprintf(ps, sizeof(ps), "%u", port);
    if (getaddrinfo(host, ps, &hints, &res) != 0 || !res) return false;
    int s = socket(res->ai_family, res->ai_socktype, 0);
    bool ok = false;
    if (s >= 0) {
        fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) | O_NONBLOCK);
        int r = connect(s, res->ai_addr, res->ai_addrlen);
        if (r == 0) ok = true;
        else if (errno == EINPROGRESS) {
            fd_set wf;
            FD_ZERO(&wf);
            FD_SET(s, &wf);
            struct timeval tv = { .tv_sec = timeout_ms / 1000, .tv_usec = (timeout_ms % 1000) * 1000 };
            if (select(s + 1, NULL, &wf, NULL, &tv) > 0) {
                int err = 0;
                socklen_t len = sizeof(err);
                getsockopt(s, SOL_SOCKET, SO_ERROR, &err, &len);
                ok = err == 0;
            }
        }
        close(s);
    }
    freeaddrinfo(res);
    return ok;
}

static bool send_str(int s, const char *str)
{
    size_t len = strlen(str), off = 0;
    while (off < len) {
        int n = send(s, str + off, len - off, 0);
        if (n <= 0) return false;
        off += n;
    }
    return true;
}

typedef struct {
    int sock;
    uint32_t next_id;
    uint8_t en1[16];
    size_t en1_len;
    int en2_size;
    bool subscribed, authorized, reconnect;
    bool back_to_main;  // left the backup pool because the main pool answers again
    char user[140];
} session_t;

static void handle_line(session_t *ss, const char *line)
{
    cJSON *root = cJSON_Parse(line);
    if (!root) return;
    const cJSON *id = cJSON_GetObjectItem(root, "id");
    const cJSON *method = cJSON_GetObjectItem(root, "method");
    const cJSON *params = cJSON_GetObjectItem(root, "params");
    const cJSON *result = cJSON_GetObjectItem(root, "result");
    if (cJSON_IsString(method)) {
        const char *m = method->valuestring;
        if (!strcmp(m, "mining.notify") && ss->subscribed) {
            if (stratum_parse_notify(params, job)) {
                // new network block: read the height from the coinbase; the previous-block
                // hash is the fallback, kept across reconnects so a block seen on the
                // first job of a new session still counts
                static uint8_t last_prev[32];
                static bool have_prev;
                int64_t now = esp_timer_get_time();
                uint32_t h = bc_height_from_coinb1(job->coinb1, job->coinb1_len);
                bool changed = have_prev && memcmp(last_prev, job->prevhash, 32);
                if (h) bc_pool_tip(h - 1, now);
                else if (changed) bc_pool_new_block(now);
                if (changed) {
                    g_pool.last_block_us = now;
                    g_pool.new_blocks++;
                }
                memcpy(last_prev, job->prevhash, 32);
                have_prev = true;
                mining_set_job(job, ss->en1, ss->en1_len, ss->en2_size);
                g_pool.state = POOL_MINING;
            } else {
                ESP_LOGW(TAG, "bad notify");
            }
        } else if (!strcmp(m, "mining.set_difficulty")) {
            const cJSON *d = cJSON_GetArrayItem(params, 0);
            if (cJSON_IsNumber(d)) {
                mining_set_difficulty(d->valuedouble);
                ESP_LOGI(TAG, "difficulty %.6g", d->valuedouble);
            }
        } else if (!strcmp(m, "mining.ping")) {
            char pong[64];
            snprintf(pong, sizeof(pong), "{\"id\":%d,\"result\":\"pong\",\"error\":null}\n", cJSON_IsNumber(id) ? id->valueint : 0);
            send_str(ss->sock, pong);
        } else if (!strcmp(m, "client.reconnect")) {
            ss->reconnect = true;
        } else if (!strcmp(m, "mining.set_extranonce")) {
            const cJSON *e1 = cJSON_GetArrayItem(params, 0), *e2 = cJSON_GetArrayItem(params, 1);
            if (cJSON_IsString(e1) && cJSON_IsNumber(e2)) {
                int n = hex_to_bytes(e1->valuestring, ss->en1, sizeof(ss->en1));
                if (n >= 0) ss->en1_len = n;
                ss->en2_size = e2->valueint;
            }
        }
    } else if (cJSON_IsNumber(id)) {
        int i = id->valueint;
        if (i == 1 && cJSON_IsArray(result) && cJSON_GetArraySize(result) >= 3) {
            const cJSON *e1 = cJSON_GetArrayItem(result, 1), *e2 = cJSON_GetArrayItem(result, 2);
            if (cJSON_IsString(e1) && cJSON_IsNumber(e2)) {
                int n = hex_to_bytes(e1->valuestring, ss->en1, sizeof(ss->en1));
                if (n >= 0) {
                    ss->en1_len = n;
                    ss->en2_size = e2->valueint;
                    ss->subscribed = true;
                    ESP_LOGI(TAG, "subscribed, extranonce2 size %d", ss->en2_size);
                }
            }
        } else if (i == 2) {
            ss->authorized = cJSON_IsTrue(result);
            g_pool.auth_failed = !ss->authorized;
            ESP_LOGI(TAG, "authorize %s", ss->authorized ? "ok" : "refused");
        } else if (i >= 10) {
            if (cJSON_IsTrue(result)) g_pool.accepted++;
            else g_pool.rejected++;
        }
    }
    cJSON_Delete(root);
}

static void session(session_t *ss)
{
    char msg[512];
    snprintf(msg, sizeof(msg), "{\"id\":1,\"method\":\"mining.subscribe\",\"params\":[\"MiniMineur/1.0\"]}\n");
    if (!send_str(ss->sock, msg)) return;
    snprintf(msg, sizeof(msg), "{\"id\":2,\"method\":\"mining.authorize\",\"params\":[\"%s\",\"x\"]}\n", ss->user);
    if (!send_str(ss->sock, msg)) return;
    snprintf(msg, sizeof(msg), "{\"id\":3,\"method\":\"mining.suggest_difficulty\",\"params\":[%.6g]}\n", SUGGESTED_DIFF);
    if (!send_str(ss->sock, msg)) return;

    char *buf = malloc(RX_BUF);
    if (!buf) return;
    size_t used = 0;
    int64_t last_rx = esp_timer_get_time(), last_ka = last_rx, last_probe = last_rx;
    while (!restart_req && !ss->reconnect && net_wifi_up()) {
        fd_set rf;
        FD_ZERO(&rf);
        FD_SET(ss->sock, &rf);
        struct timeval tv = { .tv_sec = 0, .tv_usec = 200000 };
        int r = select(ss->sock + 1, &rf, NULL, NULL, &tv);
        int64_t now = esp_timer_get_time();
        if (r < 0) break;
        if (r > 0) {
            int n = recv(ss->sock, buf + used, RX_BUF - 1 - used, 0);
            if (n <= 0) break;
            used += n;
            last_rx = now;
            buf[used] = 0;
            char *start = buf, *nl;
            while ((nl = strchr(start, '\n'))) {
                *nl = 0;
                if (nl > start) handle_line(ss, start);
                start = nl + 1;
            }
            used = strlen(start);
            memmove(buf, start, used + 1);
            if (used >= RX_BUF - 1) used = 0;  // oversized line: drop it
        }
        share_t sh;
        while (mining_next_share(&sh)) {
            snprintf(msg, sizeof(msg),
                     "{\"id\":%lu,\"method\":\"mining.submit\",\"params\":[\"%s\",\"%s\",\"%s\",\"%08lx\",\"%08lx\"]}\n",
                     (unsigned long)ss->next_id++, ss->user, sh.job_id, sh.en2_hex,
                     (unsigned long)sh.ntime, (unsigned long)sh.nonce);
            ESP_LOGI(TAG, "share diff %.6g", sh.diff);
            if (!send_str(ss->sock, msg)) goto out;
        }
        // on the backup pool: every few minutes, go back to the main pool if it answers
        if (g_pool.active == 1 && now - last_probe > PROBE_US) {
            last_probe = now;
            if (pool_reachable(g_set.pool_host, g_set.pool_port, 3000)) {
                ESP_LOGI(TAG, "main pool answers again, going back to it");
                ss->back_to_main = true;
                break;
            }
        }
        if (now - last_rx > 300 * 1000000LL) {
            ESP_LOGW(TAG, "pool silent, reconnecting");
            break;
        }
        if (now - last_ka > 120 * 1000000LL) {
            last_ka = now;
            snprintf(msg, sizeof(msg), "{\"id\":3,\"method\":\"mining.suggest_difficulty\",\"params\":[%.6g]}\n", SUGGESTED_DIFF);
            if (!send_str(ss->sock, msg)) break;
        }
    }
out:
    free(buf);
}

// Main pool first. After two attempts in a row that do not reach a working
// session, the backup pool takes over (if one is set); while on it, the main
// pool is checked every few minutes and taken back as soon as it answers.
static void stratum_task(void *arg)
{
    session_t *ss = calloc(1, sizeof(session_t));
    job = calloc(1, sizeof(stratum_job_t));
    int backoff = 5, fails = 0;
    for (;;) {
        if (restart_req) {  // new settings: start again from the main pool
            restart_req = false;
            g_pool.active = 0;
            fails = 0;
            backoff = 5;
        }
        if (!net_wifi_up() || !g_set.address[0]) {
            g_pool.state = POOL_OFFLINE;
            vTaskDelay(pdMS_TO_TICKS(1000));
            continue;
        }
        bool backup_set = g_set.pool2_host[0] && g_set.pool2_port;
        if (!backup_set) g_pool.active = 0;
        const char *host = g_pool.active ? g_set.pool2_host : g_set.pool_host;
        uint16_t port = g_pool.active ? g_set.pool2_port : g_set.pool_port;
        g_pool.state = POOL_CONNECTING;
        memset(ss, 0, sizeof(*ss));
        ss->next_id = 10;
        if (g_set.worker[0]) snprintf(ss->user, sizeof(ss->user), "%s.%s", g_set.address, g_set.worker);
        else snprintf(ss->user, sizeof(ss->user), "%s", g_set.address);
        ESP_LOGI(TAG, "connecting to %s:%u (%s pool)", host, port, g_pool.active ? "backup" : "main");
        ss->sock = pool_connect(host, port);
        if (ss->sock >= 0) {
            session(ss);
            close(ss->sock);
        }
        mining_pause();
        g_pool.state = POOL_OFFLINE;
        if (restart_req) continue;
        if (ss->back_to_main) {
            g_pool.active = 0;
            g_pool.switches++;
            fails = 0;
            backoff = 5;
            continue;
        }
        if (ss->subscribed) {
            fails = 0;
            backoff = 5;
        } else if (++fails >= 2 && backup_set) {
            g_pool.active = !g_pool.active;
            g_pool.switches++;
            ESP_LOGW(TAG, "%s pool does not answer, switching to the %s pool", g_pool.active ? "main" : "backup",
                     g_pool.active ? "backup" : "main");
            fails = 0;
            backoff = 5;
            continue;
        }
        ESP_LOGW(TAG, "disconnected, retry in %d s", backoff);
        for (int i = 0; i < backoff * 10 && !restart_req; i++) vTaskDelay(pdMS_TO_TICKS(100));
        if (backoff < 60) backoff *= 2;
    }
}

void stratum_start(void)
{
    xTaskCreatePinnedToCore(stratum_task, "stratum", 6144, NULL, 4, NULL, 0);
}
