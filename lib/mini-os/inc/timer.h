/**
 * @file timer.h
 * @author H-000-H
 * @brief Hardware-tick and software-thread timer API
 * @copyright SPDX-License-Identifier: Apache-2.0
 */
#ifndef TIMER_H
#define TIMER_H
#include <list.h>
#include <mini_config.h>
#include <obj.h>
#include <redef.h>
#if defined(__cplusplus)
extern "C"
{
#endif

#if MINI_OS_TIMER

typedef void (*mini_os_timer_callback)(void* param);
typedef struct mini_os_timer mini_os_timer_t;
#define MINI_OS_TIMER_FLAG_ONE_SHOT 0x00
#define MINI_OS_TIMER_FLAG_PERIODIC 0x01

#define MINI_OS_TIMER_FLAG_HARD 0x00
#define MINI_OS_TIMER_FLAG_SOFT 0x02

#define MINI_OS_TIMER_FLAG_ACTIVE 0x04
#define MINI_OS_TIMER_FLAG_INACTIVE 0x00

/** @brief Timer descriptor. */
typedef struct mini_os_timer
{
    mini_os_list_t         list_node;                            /**< Node in wheel slot or soft-pending queue */
    char                   timer_name[MINI_OS_THREADS_NAME_LEN]; /**< NUL-terminated object name */
    mini_os_timer_callback callback;                             /**< Expiration callback */
    void*                  arg;                                  /**< Opaque argument passed to callback */
    mini_os_tick_t         trigger_tick;                         /**< Period in OS ticks (> 0) */
    mini_os_uint32_t       round;                                /**< Remaining wheel revolutions before expiry */
    mini_os_uint8_t        flag;                                 /**< Bit 0: PERIODIC, bit 1: SOFT, bit 2: ACTIVE */
    mini_os_obj_t          obj;                                  /**< Storage ownership (ref stays 1; never parks callers) */
#if MINI_OS_FIND_BY_NAME
    mini_os_list_t list_name_node; /**< Node in global name registry */
#endif
} mini_os_timer_t;

/**
 * @brief Allocate and initialize a timer (created stopped).
 * @param[in] name Object name (MINI_OS_NULL for unnamed).
 * @param[in] cb Expiration callback (non-NULL).
 * @param[in] arg Opaque argument passed to @p cb.
 * @param[in] trigger_tick Period in ticks (> 0).
 * @param[in] trigger_num MINI_OS_TIMER_FLAG_ONE_SHOT or MINI_OS_TIMER_FLAG_PERIODIC.
 * @param[in] trigger_mode MINI_OS_TIMER_FLAG_HARD or MINI_OS_TIMER_FLAG_SOFT.
 * @return Timer handle, or MINI_OS_NULL on invalid arguments or allocation failure.
 * @note HARD callbacks execute in SysTick ISR context and must not block; SOFT callbacks
 *       execute on the timer service thread and may block.
 */
mini_os_timer_t* mini_os_timer_create(const char* name, mini_os_timer_callback cb, void* arg, mini_os_tick_t trigger_tick, mini_os_uint8_t trigger_num, mini_os_uint8_t trigger_mode);

/**
 * @brief Initialize a timer over caller-provided storage (created stopped).
 * @param[in] name Object name (MINI_OS_NULL for unnamed).
 * @param[in] cb Expiration callback (non-NULL).
 * @param[in] arg Opaque argument passed to @p cb.
 * @param[in] trigger_tick Period in ticks (> 0).
 * @param[in] trigger_num MINI_OS_TIMER_FLAG_ONE_SHOT or MINI_OS_TIMER_FLAG_PERIODIC.
 * @param[in] trigger_mode MINI_OS_TIMER_FLAG_HARD or MINI_OS_TIMER_FLAG_SOFT.
 * @param[out] timer Caller-provided descriptor storage.
 * @return @p timer on success, or MINI_OS_NULL on invalid arguments.
 * @note See mini_os_timer_create() for HARD vs SOFT callback context rules.
 */
mini_os_timer_t* mini_os_timer_create_static(const char* name, mini_os_timer_callback cb, void* arg, mini_os_tick_t trigger_tick, mini_os_uint8_t trigger_num, mini_os_uint8_t trigger_mode, mini_os_timer_t* timer);

/**
 * @brief Stop and free a heap-allocated timer.
 * @param[in] timer Target timer.
 * @return MINI_OS_OK, MINI_OS_ERR_INVAL, or MINI_OS_ERR_NOTSUPP (static storage).
 */
mini_os_err_t mini_os_timer_delete(mini_os_timer_t* timer);

/**
 * @brief Stop and clear a static timer (never frees caller storage).
 * @param[in] timer Target static timer.
 * @return MINI_OS_OK, MINI_OS_ERR_INVAL, or MINI_OS_ERR_NOTSUPP (heap-allocated).
 */
mini_os_err_t mini_os_timer_delete_static(mini_os_timer_t* timer);

/**
 * @brief Start or restart a timer for its full period from now.
 * @param[in] timer Target timer.
 * @return MINI_OS_OK or MINI_OS_ERR_INVAL.
 * @note First start of a SOFT timer lazily spawns the timer service thread (call from
 *       thread or pre-scheduler main context).
 */
mini_os_err_t mini_os_timer_start(mini_os_timer_t* timer);

/**
 * @brief Stop a timer without destroying its descriptor.
 * @param[in] timer Target timer.
 * @return MINI_OS_OK or MINI_OS_ERR_INVAL.
 */
mini_os_err_t mini_os_timer_stop(mini_os_timer_t* timer);

/**
 * @brief Update a timer's period (immediately re-arms if currently active).
 * @param[in] timer Target timer.
 * @param[in] trigger_tick New period in ticks (> 0).
 * @return MINI_OS_OK or MINI_OS_ERR_INVAL.
 */
mini_os_err_t mini_os_timer_set_trigger_tick(mini_os_timer_t* timer, mini_os_tick_t trigger_tick);

/**
 * @brief Update a timer's callback and argument.
 * @param[in] timer Target timer.
 * @param[in] cb New callback (non-NULL).
 * @param[in] arg Opaque argument passed to @p cb.
 * @return MINI_OS_OK or MINI_OS_ERR_INVAL.
 */
mini_os_err_t mini_os_timer_set_callback(mini_os_timer_t* timer, mini_os_timer_callback cb, void* arg);

/**
 * @brief Advance the timer wheel by one tick and dispatch expired timers (SysTick ISR internal).
 * @note HARD callbacks run inline in ISR context; SOFT timers are queued for the service thread.
 */
void mini_os_timer_tick(void);

#endif /* MINI_OS_TIMER */

#if defined(__cplusplus)
}
#endif
#endif
