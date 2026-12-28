#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#define STRATUM_MAX_BRANCH 24
#define STRATUM_MAX_CB 2048

typedef struct {
    char job_id[64];
    uint8_t prevhash[32];          // header byte order
    uint8_t coinb1[STRATUM_MAX_CB];
    size_t coinb1_len;
    uint8_t coinb2[STRATUM_MAX_CB];
    size_t coinb2_len;
    uint8_t branch[STRATUM_MAX_BRANCH][32];
    int nbranch;
    uint32_t version, nbits, ntime;
    bool clean;
} stratum_job_t;

int hex_to_bytes(const char *hex, uint8_t *out, size_t max);
void bytes_to_hex(const uint8_t *in, size_t len, char *out);

// Fills `job` from the params array of a mining.notify message.
// `params_json` is the cJSON array (typed void* to keep cJSON out of headers).
bool stratum_parse_notify(const void *params_json, stratum_job_t *job);

// Builds the 80-byte header (nonce = 0) for this job and extranonces.
void stratum_build_header(const stratum_job_t *job, const uint8_t *en1, size_t en1_len,
                          const uint8_t *en2, size_t en2_len, uint8_t header[80]);
