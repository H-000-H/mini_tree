/**
 * @file schedule.h
 * @author H-000-H
 * @brief Kernel scheduler, time wheel, and sync-wait API
 * @copyright SPDX-License-Identifier: Apache-2.0
 */
#ifndef SCHEDULE_H
#define SCHEDULE_H
#include "minierr.h"
#ifdef __cplusplus
extern "C"
{
#endif
#include <list.h>
#include <mini_config.h>
#include <redef.h>
#include <thread.h>

/** @brief Convert ticks to milliseconds (integer math) */
#define MINI_OS_TICK_TO_MS(ticks) (((mini_os_uint32_t)(ticks) * 1000u) / MINI_OS_DEFAULT_SYSTICK)

/** @brief Convert milliseconds to ticks (integer math) */
#define MINI_OS_MS_TO_TICK(ms) (((mini_os_uint32_t)(ms) * MINI_OS_DEFAULT_SYSTICK) / 1000u)

extern mini_os_uint32_t g_priority;                           /**< Ready/running bitmap (bit i = priority i non-empty; 0 = highest) */
extern mini_os_list_t   g_ready_running_list[MINI_OS_PRIORITY]; /**< Per-priority ready/running queue heads (running thread stays linked) */

typedef struct mini_os_schedule mini_os_schedule_t;
/**
 * @brief Kernel scheduler state
 */
struct mini_os_schedule
{
    mini_os_tick_t  init_tick;        /**< Initial quantum ticks */
    mini_os_tick_t  remain_tick;      /**< Remaining quantum ticks */
    mini_os_uint8_t init_priority;    /**< Initial priority */
    mini_os_uint8_t current_priority; /**< Active priority */
};

/**
 * @brief Initialize ready queues, time wheel, and DL accounting
 * @return MINI_OS_OK
 * @note Must be called before creating or starting any thread.
 */
mini_os_err_t mini_os_schedule_init(void);

/**
 * @brief Configure exception priorities and trigger the first context switch
 * @return MINI_OS_OK
 */
mini_os_err_t mini_os_schedule_start(void);

/**
 * @brief Trigger an immediate context switch from thread context
 * @return MINI_OS_OK
 * @note Kernel internal; applications should call mini_os_thread_yield().
 */
mini_os_err_t mini_os_schedule_yield(void);

/**
 * @brief Pend a context switch on ISR exit if a higher-ranked thread is ready
 * @return MINI_OS_OK
 * @note Call once at the end of ISRs that wake threads via *_isr APIs. Never blocks
 *       in ISR; under BASEPRI, caller ISR priority must be >= MINI_OS_IRQ_MAX_SYSCALL_PRIORITY.
 */
mini_os_err_t mini_os_schedule_yield_isr(void);

/**
 * @brief Block the current thread in the time wheel for ticks (> 0)
 * @param[in] ticks Delay in ticks (0 or non-thread context returns immediately)
 */
void mini_os_schedule_delay(mini_os_uint32_t ticks);

/**
 * @brief Insert a non-runnable thread into its appropriate ready queue and mark READY
 * @param[in] thread Thread to ready
 * @return MINI_OS_OK on success, MINI_OS_ERR_INVAL on NULL/already-runnable thread or invalid priority
 */
mini_os_err_t mini_os_add_thread_to_ready_running_list(mini_os_thread_t* thread);

/**
 * @brief Unlink a READY/RUNNING thread from its ready queue
 * @param[in] thread Thread to unlink
 * @return MINI_OS_OK on success, MINI_OS_ERR_INVAL on NULL/non-runnable thread or invalid priority
 * @note Leaves thread->state unchanged so the caller can set the target state.
 */
mini_os_err_t mini_os_remove_thread_from_ready_running_list(mini_os_thread_t* thread);

/**
 * @brief Unlink a BLOCKED thread from the time wheel
 * @param[in] thread Thread to unlink (must be MINI_OS_THREAD_STATE_BLOCKED)
 * @return MINI_OS_OK on success, MINI_OS_ERR_INVAL on NULL or non-BLOCKED thread
 * @note Leaves thread->state as BLOCKED for the caller to transition.
 */
mini_os_err_t mini_os_wheel_remove(mini_os_thread_t* thread);

/**
 * @brief Park an unlinked thread in the time wheel and mark BLOCKED
 * @param[in] thread Thread to park
 * @param[in] ticks Delay in ticks (> 0)
 * @return MINI_OS_OK on success, MINI_OS_ERR_INVAL on NULL thread or 0 ticks
 * @note Caller must hold the IRQ lock.
 */
mini_os_err_t mini_os_wheel_insert(mini_os_thread_t* thread, mini_os_uint32_t ticks);

/**
 * @brief Query remaining ticks for a thread parked in the time wheel
 * @param[in] thread Thread to query
 * @return Remaining ticks, or 0 if not parked in the wheel
 */
mini_os_uint32_t mini_os_wheel_remain(mini_os_thread_t* thread);

/**
 * @brief Atomically park the running thread on a sync wait list (and optional wheel timeout)
 * @param[in] wait_list Sync-object wait list
 * @param[in] wait_mask Expected event bits (0 for non-event objects)
 * @param[in] timeout_tick MINI_OS_WAIT_FOREVER ((mini_os_tick_t)-1) or finite tick timeout (> 0)
 * @param[in] irq_level Saved IRQ state from caller's condition check (consumed/restored here)
 * @param[in] wait_obj Acquired sync object tracked for cleanup if thread is deleted while parked
 * @param[in] wait_storage Backing storage passed to mini_os_obj_release() on forced drop
 * @param[in] wait_size Descriptor size passed to mini_os_obj_release() on forced drop
 * @return MINI_OS_OK if woken by event, MINI_OS_ERR_TIMEOUT on timeout/cancel, MINI_OS_ERR_INVAL on bad args
 * @note Thread context only. Caller still releases wait_obj normally after this function returns.
 */
mini_os_err_t mini_os_sync_wait_park(mini_os_list_t* wait_list, mini_os_uint32_t wait_mask, mini_os_tick_t timeout_tick, mini_os_irq_t irq_level, mini_os_obj_t* wait_obj, void* wait_storage, mini_os_size_t wait_size);

/**
 * @brief Record an acquired sync-object reference on a TCB about to park
 * @param[in,out] thread Parking thread
 * @param[in] obj Object acquired via mini_os_obj_acquire()
 * @param[in] storage Descriptor storage for reclamation
 * @param[in] size Descriptor size in bytes
 * @note Caller must hold the IRQ lock.
 */
void mini_os_sync_wait_ref_push(mini_os_thread_t* thread, mini_os_obj_t* obj, void* storage, mini_os_size_t size);

/**
 * @brief Pop the most recent in-flight sync-object reference after unparking
 * @param[in,out] thread Unparked thread
 * @note Caller must hold the IRQ lock; does not call mini_os_obj_release().
 */
void mini_os_sync_wait_ref_pop(mini_os_thread_t* thread);

/**
 * @brief Release all recorded in-flight sync-object references of a thread being deleted
 * @param[in,out] thread Thread undergoing deletion
 * @note Caller must hold the IRQ lock.
 */
void mini_os_sync_wait_ref_drop_all(mini_os_thread_t* thread);

/**
 * @brief Unpark one thread from its sync wait list (and time wheel if timed) into ready state
 * @param[in,out] thread Parked thread
 * @param[in] succeeded MINI_OS_TRUE -> park returns MINI_OS_OK; MINI_OS_FALSE -> MINI_OS_ERR_TIMEOUT
 * @note Caller must hold the IRQ lock.
 */
void mini_os_sync_wake_thread(mini_os_thread_t* thread, mini_os_bool_t succeeded);

/**
 * @brief Wake every thread parked on a sync wait list
 * @param[in] wait_list Wait list to drain
 * @param[in] succeeded Wake status stored on each thread
 * @return MINI_OS_TRUE if at least one thread was woken
 * @note Caller must hold the IRQ lock.
 */
mini_os_bool_t mini_os_sync_wake_all(mini_os_list_t* wait_list, mini_os_bool_t succeeded);

/** @brief Return highest ready priority (lowest bit index), or MINI_OS_PRIORITY if none */
MINI_OS_STATIC_INLINE mini_os_uint8_t mini_os_get_highest_priority(void)
{
    mini_os_uint32_t group = g_priority;

    if (group == 0u)
        return (mini_os_uint8_t)MINI_OS_PRIORITY;
    return (mini_os_uint8_t)MINI_OS_CTZ(group);
}

#if MINI_OS_LONG_TIME
/**
 * @brief Read the 64-bit OS tick count (low 32-bit tick + wrap count)
 * @param[out] tick Low 32 bits of global tick
 * @param[out] overflow Number of 32-bit wrap-arounds
 * @return MINI_OS_OK
 */
mini_os_err_t mini_os_get_tick_long_time(mini_os_uint32_t* tick, mini_os_uint32_t* overflow);
#endif

/**
 * @brief Read the current 32-bit OS tick count
 * @param[out] tick Receives current global tick
 * @return MINI_OS_OK
 */
mini_os_err_t mini_os_get_tick(mini_os_tick_t* tick);

/**
 * @brief Compute ticks remaining until an absolute deadline (wrap-safe)
 * @param[in] deadline Target absolute tick
 * @return Remaining ticks, or 0 if deadline has arrived or passed
 */
mini_os_uint32_t mini_os_tick_until(mini_os_uint32_t deadline);

#if MINI_OS_THREAD_DEADLINE
/**
 * @brief Reserve CBS bandwidth (runtime / period) against the global DL admission cap
 * @param[in] runtime Budget per period in ticks (> 0)
 * @param[in] period Period in ticks (> 0)
 * @return MINI_OS_OK if admitted, MINI_OS_ERR_BUSY if cap (95%) would be exceeded
 */
mini_os_err_t mini_os_dl_bandwidth_reserve(mini_os_tick_t runtime, mini_os_tick_t period);

/** @brief Register/unregister a DL task in s_dl_all_list for periodic boundary sweeps */
void mini_os_dl_all_list_add(mini_os_thread_t* thread);
void mini_os_dl_all_list_remove(mini_os_thread_t* thread);

/**
 * @brief Release CBS bandwidth previously reserved by mini_os_dl_bandwidth_reserve()
 * @param[in] runtime Admitted budget in ticks
 * @param[in] period Admitted period in ticks
 */
void mini_os_dl_bandwidth_release(mini_os_tick_t runtime, mini_os_tick_t period);

/**
 * @brief Callback invoked when a DL job misses its deadline
 * @note Runs in SysTick ISR with interrupts masked (or in mini_os_deadline_job_finish() on late finish);
 *       must be non-blocking.
 */
typedef void (*mini_os_dl_miss_hook_t)(mini_os_thread_t* thread, mini_os_tick_t missed_deadline, void* param);

/**
 * @brief Register or clear the global DL deadline-miss callback
 * @param[in] hook Callback, or MINI_OS_NULL to clear
 * @param[in] param Opaque argument passed to hook
 * @return MINI_OS_OK
 */
mini_os_err_t mini_os_dl_miss_hook_set(mini_os_dl_miss_hook_t hook, void* param);

/**
 * @brief Callback invoked from mini_os_deadline_job_finish() in thread context
 */
typedef void (*mini_os_dl_finish_hook_t)(mini_os_thread_t* thread, mini_os_tick_t deadline, void* param);

/**
 * @brief Register or clear the global DL job-finish callback
 * @param[in] hook Callback, or MINI_OS_NULL to clear
 * @param[in] param Opaque argument passed to hook
 * @return MINI_OS_OK
 */
mini_os_err_t mini_os_dl_finish_hook_set(mini_os_dl_finish_hook_t hook, void* param);
#endif /* MINI_OS_THREAD_DEADLINE */

/**
 * @brief Configure and start the SysTick timer (weak override point)
 * @param[in] ticks_per_ms Reload scaling (0 uses 1000 / MINI_OS_DEFAULT_SYSTICK)
 */
void mini_os_systick_init(mini_os_uint32_t ticks_per_ms);

/**
 * @brief SysTick vector handler
 */
void mini_os_systick_handler(void);

#ifdef __cplusplus
}
#endif
#endif
