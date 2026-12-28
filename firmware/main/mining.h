#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "stratum_job.h"

// Difficulty of a "good calculation" shown on screen. public-pool.io sets the
// pool bar at 1 (about one share every 4 hours at 300 kH/s), too rare to watch.
#define MINING_NICE_DIFF 0.0003

typedef struct {
    char job_id[64];
    char en2_hex[17];
    uint32_t ntime;
    uint32_t nonce;
    double diff;
} share_t;

typedef struct {
    volatile uint32_t candidates;    // hashes passing the 16-bit filter (rain drops)
    volatile uint32_t shares_found;  // above pool difficulty (sent to the pool)
    volatile uint32_t nice_found;    // above MINING_NICE_DIFF: the orange squares on screen
    volatile uint32_t blocks_found;  // above network difficulty
    volatile uint32_t hw_errors;     // hardware results that failed the software re-check
    volatile double best_diff;
    bool hw_ok;                      // hardware SHA in use
    bool hw_fast;                    // optimised register writes in use
    bool hw_pipe;                    // pipelined register writes (next block written while the engine computes)
    bool hw_asm;                     // same pipeline in assembly
    bool hw_quiet;                   // assembly loop with this core's interrupts masked per range
    float bench_fast, bench_pipe, bench_asm, bench_quiet;  // kH/s of each hardware loop, measured at start-up
} mining_stats_t;

extern mining_stats_t g_mining;

void mining_init(void);
void mining_start_workers(void);
// New job from the pool. Thread safe.
void mining_set_job(const stratum_job_t *job, const uint8_t *en1, size_t en1_len, int en2_size);
void mining_set_difficulty(double diff);
double mining_difficulty(void);
void mining_pause(void);
// Stops hashing while on (firmware update), keeps the job.
void mining_hold(bool on);
bool mining_held(void);
// Next share to send (non blocking). Returns false if none.
bool mining_next_share(share_t *out);
// Wrapping counter of nonces tried (use differences for the hash rate).
uint32_t mining_hash_counter(void);
uint32_t mining_hw_counter(void);  // hashes by the SHA engine
uint32_t mining_sw_counter(void);  // hashes in software (second core)
