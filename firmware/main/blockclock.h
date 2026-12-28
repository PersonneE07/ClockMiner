#pragma once
// Knows when the latest Bitcoin block arrived, from two sources:
// the pool (height read from each job, arrival seen live) and
// mempool.space (tip height and block time, polled every few minutes).
// Pure logic, no ESP-IDF calls: times are passed in.
#include <stdint.h>
#include <stddef.h>

// Height of the block a job builds on, read from the coinbase start (BIP34). 0 if not found.
uint32_t bc_height_from_coinb1(const uint8_t *cb, size_t len);

void bc_reset(void);
// The pool's current job builds on tip_height. now_us: monotonic microseconds.
void bc_pool_tip(uint32_t tip_height, int64_t now_us);
// The pool changed blocks but its height could not be read.
void bc_pool_new_block(int64_t now_us);
// mempool.space tip: height and block time (unix seconds), now_unix: wall clock.
void bc_net_tip(uint32_t height, int64_t block_unix, int64_t now_unix, int64_t now_us);

int bc_age_s(int64_t now_us);   // seconds since the latest block, -1 if unknown
uint32_t bc_blocks(void);       // block changes seen since boot
uint32_t bc_height(void);       // latest known height, 0 if unknown
const char *bc_source(void);    // "pool", "mempool" or "none"
