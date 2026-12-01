/* Harness shared by every phase file: counters, CHECK macro, mini-os includes. */
#ifndef TST_H
#define TST_H

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "event.h"
#include "memory.h"
#include "mutex.h"
#include "port.h"
#include "queue.h"
#include "schedule.h"
#include "semaphore.h"
#include "spinlock.h"
#include "thread.h"
#include "timer.h"

extern int g_pass;
extern int g_fail;

/* millisecond tick, the meaning HAL_GetTick had in the F103 harness */
static inline uint32_t HAL_GetTick(void)
{
    mini_os_tick_t t = 0;
    (void)mini_os_get_tick(&t);
    return (uint32_t)t;
}

#define CHECK(name, cond)                                                  \
    do {                                                                   \
        if (cond) { g_pass++; printf("  [ok]   %s\n", name); }               \
        else      { g_fail++; printf("  [FAIL] %s\n", name); }               \
    } while (0)

#define MT_LOG_INFO(tag, ...)  do { printf(__VA_ARGS__); printf("\n"); } while (0)
#define MT_LOG_ERROR(tag, ...) do { printf(__VA_ARGS__); printf("\n"); } while (0)

#define ST_N        6
#define ST_ITER     120
#define LC_N        100
#define SM_THREADS  6
#define SM_ROUNDS   200
#define Q_PROD      2
#define Q_CONS      2
#define Q_PER_PROD  150
#define TMR_N       4

#endif /* TST_H */
