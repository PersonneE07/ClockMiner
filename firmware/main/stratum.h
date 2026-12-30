#pragma once
#include <stdint.h>
#include <stdbool.h>

enum { POOL_OFFLINE = 0, POOL_CONNECTING = 1, POOL_MINING = 2 };

typedef struct {
    volatile int state;
    volatile uint32_t accepted, rejected;
    volatile uint32_t new_blocks;   // network blocks seen since boot
    volatile int64_t last_block_us; // esp_timer time of the last new block, 0 if none yet
    volatile bool auth_failed;      // the pool refused the address
    volatile int active;            // 0 main pool, 1 backup pool
    volatile uint32_t switches;     // pool changes since boot
} pool_status_t;

extern pool_status_t g_pool;

void stratum_start(void);
// Asks the client to reconnect (settings changed).
void stratum_restart(void);
