#include "stratum_job.h"
#include "sha256_sw.h"
#include "cJSON.h"
#include <string.h>
#include <stdlib.h>

static int hexval(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

int hex_to_bytes(const char *hex, uint8_t *out, size_t max)
{
    size_t n = strlen(hex);
    if (n % 2 || n / 2 > max) return -1;
    for (size_t i = 0; i < n / 2; i++) {
        int hi = hexval(hex[2 * i]), lo = hexval(hex[2 * i + 1]);
        if (hi < 0 || lo < 0) return -1;
        out[i] = (uint8_t)(hi << 4 | lo);
    }
    return (int)(n / 2);
}

void bytes_to_hex(const uint8_t *in, size_t len, char *out)
{
    static const char d[] = "0123456789abcdef";
    for (size_t i = 0; i < len; i++) {
        out[2 * i] = d[in[i] >> 4];
        out[2 * i + 1] = d[in[i] & 15];
    }
    out[2 * len] = 0;
}

static bool hex_u32(const cJSON *item, uint32_t *v)
{
    if (!cJSON_IsString(item) || strlen(item->valuestring) != 8) return false;
    uint8_t b[4];
    if (hex_to_bytes(item->valuestring, b, 4) != 4) return false;
    *v = ((uint32_t)b[0] << 24) | ((uint32_t)b[1] << 16) | ((uint32_t)b[2] << 8) | b[3];
    return true;
}

bool stratum_parse_notify(const void *params_json, stratum_job_t *job)
{
    const cJSON *p = (const cJSON *)params_json;
    if (!cJSON_IsArray(p) || cJSON_GetArraySize(p) < 9) return false;
    const cJSON *id = cJSON_GetArrayItem(p, 0);
    const cJSON *prev = cJSON_GetArrayItem(p, 1);
    const cJSON *cb1 = cJSON_GetArrayItem(p, 2);
    const cJSON *cb2 = cJSON_GetArrayItem(p, 3);
    const cJSON *br = cJSON_GetArrayItem(p, 4);
    if (!cJSON_IsString(id) || !cJSON_IsString(prev) || !cJSON_IsString(cb1) ||
        !cJSON_IsString(cb2) || !cJSON_IsArray(br)) return false;
    if (strlen(id->valuestring) >= sizeof(job->job_id)) return false;
    strcpy(job->job_id, id->valuestring);

    // Stratum sends the previous hash with each 32-bit word byte-swapped
    // compared to the header layout.
    uint8_t ph[32];
    if (hex_to_bytes(prev->valuestring, ph, 32) != 32) return false;
    for (int w = 0; w < 8; w++)
        for (int k = 0; k < 4; k++) job->prevhash[4 * w + k] = ph[4 * w + 3 - k];

    int n1 = hex_to_bytes(cb1->valuestring, job->coinb1, STRATUM_MAX_CB);
    int n2 = hex_to_bytes(cb2->valuestring, job->coinb2, STRATUM_MAX_CB);
    if (n1 < 0 || n2 < 0) return false;
    job->coinb1_len = n1;
    job->coinb2_len = n2;

    int nb = cJSON_GetArraySize(br);
    if (nb > STRATUM_MAX_BRANCH) return false;
    for (int i = 0; i < nb; i++) {
        const cJSON *b = cJSON_GetArrayItem(br, i);
        if (!cJSON_IsString(b) || hex_to_bytes(b->valuestring, job->branch[i], 32) != 32) return false;
    }
    job->nbranch = nb;
    if (!hex_u32(cJSON_GetArrayItem(p, 5), &job->version)) return false;
    if (!hex_u32(cJSON_GetArrayItem(p, 6), &job->nbits)) return false;
    if (!hex_u32(cJSON_GetArrayItem(p, 7), &job->ntime)) return false;
    job->clean = cJSON_IsTrue(cJSON_GetArrayItem(p, 8));
    return true;
}

static void put_le32(uint8_t *p, uint32_t v)
{
    p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24;
}

void stratum_build_header(const stratum_job_t *job, const uint8_t *en1, size_t en1_len,
                          const uint8_t *en2, size_t en2_len, uint8_t header[80])
{
    size_t len = job->coinb1_len + en1_len + en2_len + job->coinb2_len;
    uint8_t *cb = malloc(len);
    uint8_t root[32];
    if (!cb) {
        memset(header, 0, 80);
        return;
    }
    size_t o = 0;
    memcpy(cb + o, job->coinb1, job->coinb1_len); o += job->coinb1_len;
    memcpy(cb + o, en1, en1_len); o += en1_len;
    memcpy(cb + o, en2, en2_len); o += en2_len;
    memcpy(cb + o, job->coinb2, job->coinb2_len);
    sha256d(cb, len, root);
    free(cb);
    uint8_t pair[64];
    for (int i = 0; i < job->nbranch; i++) {
        memcpy(pair, root, 32);
        memcpy(pair + 32, job->branch[i], 32);
        sha256d(pair, 64, root);
    }
    put_le32(header, job->version);
    memcpy(header + 4, job->prevhash, 32);
    memcpy(header + 36, root, 32);
    put_le32(header + 68, job->ntime);
    put_le32(header + 72, job->nbits);
    put_le32(header + 76, 0);
}
