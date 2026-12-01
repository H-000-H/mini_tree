/**
 * @file mutex.h
 * @author H-000-H
 * @brief Mutex API (optional recursion, priority and deadline inheritance)
 * @copyright SPDX-License-Identifier: Apache-2.0
 */
#ifndef MUTEX_H
#define MUTEX_H
#include <obj.h>
#include <redef.h>
#include <semaphore.h>
#include <thread.h>
#if defined(__cplusplus)
extern "C"
{
#endif
// clang-format off
typedef struct mini_os_mutex mini_os_mutex_t;

/**
 * @brief Mutex descriptor.
 * @note Inheritance is tracked per owner via owner->hold_list: effective priority is
 *       min(base_priority, highest waiter across all held mutexes), and in EDF /
 *       SCHED_DEADLINE builds TCB dl_deadline_inherit tracks the earliest waiter
 *       deadline without altering the owner's own dl_deadline_time (preserving CBS).
 */
struct mini_os_mutex
{
    mini_os_semaphore_t semaphore;      /**< Embedded binary semaphore (count/max_count = 1) */
    mini_os_uint8_t     depth;          /**< Same-owner lock count (0 = unlocked) */
    mini_os_bool_t      is_recursive;    /**< MINI_OS_TRUE if owner re-locking is allowed */
    mini_os_thread_t*   owner;          /**< Holding thread, or MINI_OS_NULL when unlocked */
    mini_os_list_t      hold_node;      /**< Links into owner->hold_list while held */
    mini_os_obj_t       obj;            /**< Object lifecycle, reference count, and kill policy */
#if MINI_OS_FIND_BY_NAME
    mini_os_list_t g_list_node;         /**< Node in global name registry */
#endif
};

/**
 * @brief Allocate a non-recursive mutex (created unlocked).
 * @param[in] name Object name (MINI_OS_NULL for unnamed).
 * @return Mutex handle, or MINI_OS_NULL on allocation failure.
 */
mini_os_mutex_t* mini_os_mutex_create(const char* name);

/**
 * @brief Delete a heap-allocated mutex.
 * @param[in] mutex Target mutex.
 * @return MINI_OS_OK, MINI_OS_ERR_INVAL, MINI_OS_ERR_NOTSUPP (static storage), or
 *         MINI_OS_ERR_REJECT (owned, waited on, or in flight without kill enabled).
 * @note With kill enabled, parked waiters wake with MINI_OS_ERR_TIMEOUT, the owner's
 *       boost from this mutex is dropped, and its later unlock returns MINI_OS_ERR_INVAL.
 */
mini_os_err_t mini_os_mutex_delete(mini_os_mutex_t* mutex);

/**
 * @brief Initialize a non-recursive mutex over caller-provided storage (created unlocked).
 * @param[out] mutex Caller-provided descriptor storage.
 * @param[in] name Object name (MINI_OS_NULL for unnamed).
 * @return @p mutex on success, or MINI_OS_NULL if NULL.
 */
mini_os_mutex_t* mini_os_mutex_create_static(mini_os_mutex_t* mutex, const char* name);

/**
 * @brief Delete a static mutex (clears descriptor, never frees).
 * @param[in] mutex Target static mutex.
 * @return Same status codes as mini_os_mutex_delete() (MINI_OS_ERR_NOTSUPP if heap-allocated).
 */
mini_os_err_t mini_os_mutex_delete_static(mini_os_mutex_t* mutex);

/**
 * @brief Allocate a recursive mutex (created unlocked).
 * @param[in] name Object name (MINI_OS_NULL for unnamed).
 * @return Mutex handle, or MINI_OS_NULL on allocation failure.
 */
mini_os_mutex_t* mini_os_mutex_recursive_create(const char* name);

/**
 * @brief Initialize a recursive mutex over caller-provided storage (created unlocked).
 * @param[in] name Object name (MINI_OS_NULL for unnamed).
 * @param[out] mutex Caller-provided descriptor storage.
 * @return @p mutex on success, or MINI_OS_NULL if NULL.
 */
mini_os_mutex_t* mini_os_mutex_recursive_create_static(const char* name, mini_os_mutex_t* mutex);

/**
 * @brief Lock a mutex with transitive priority and deadline inheritance.
 * @param[in] mutex Target mutex.
 * @param[in] timeout_tick 0 (non-blocking), MINI_OS_WAIT_FOREVER, or max ticks to block.
 * @return MINI_OS_OK, MINI_OS_ERR_INVAL, MINI_OS_ERR_AGAIN (contested and timeout 0),
 *         MINI_OS_ERR_BUSY (non-recursive owner re-lock or depth overflow),
 *         MINI_OS_ERR_TIMEOUT (expired or kill-deleted while parked), or
 *         MINI_OS_ERR_REJECT (already destroyed).
 * @note Blocking boosts the owner's priority and inherited deadline (EDF / SCHED_DEADLINE)
 *       transitively up to MINI_OS_MUTEX_PI_CHAIN_MAX links; boosts are recomputed on
 *       timeout, unlock, or kill-delete.
 */
mini_os_err_t mini_os_mutex_lock(mini_os_mutex_t* mutex, mini_os_tick_t timeout_tick);

/**
 * @brief Unlock a mutex (owner only; final unlock recomputes owner priority/deadline).
 * @param[in] mutex Target mutex.
 * @return MINI_OS_OK, MINI_OS_ERR_INVAL (not owner), or MINI_OS_ERR_BUSY.
 */
mini_os_err_t mini_os_mutex_unlock(mini_os_mutex_t* mutex);

/**
 * @brief Non-blocking try-lock from ISR context (ownership attributed to interrupted thread).
 * @param[in] mutex Target mutex.
 * @return MINI_OS_OK, MINI_OS_ERR_INVAL, MINI_OS_ERR_AGAIN (contested), or MINI_OS_ERR_BUSY.
 * @note Never blocks or triggers priority inheritance.
 */
mini_os_err_t mini_os_mutex_lock_isr(mini_os_mutex_t* mutex);

/**
 * @brief Unlock a mutex from ISR context (interrupted thread must be owner).
 * @param[in] mutex Target mutex.
 * @return Same status codes as mini_os_mutex_unlock().
 * @note Defers context switch; call mini_os_schedule_yield_isr() before exiting the ISR.
 */
mini_os_err_t mini_os_mutex_unlock_isr(mini_os_mutex_t* mutex);

/**
 * @brief Allow delete to force-release a busy mutex (waiters wake with MINI_OS_ERR_TIMEOUT).
 * @param[in,out] mutex Target mutex.
 * @return MINI_OS_OK or MINI_OS_ERR_INVAL.
 */
mini_os_err_t mini_os_mutex_enable_kill(mini_os_mutex_t* mutex);

/**
 * @brief Recompute effective priority/deadline of a thread across held and waited mutexes.
 * @param[in,out] thread Target thread (kernel internal).
 * @return MINI_OS_OK or MINI_OS_ERR_INVAL.
 */
mini_os_err_t mini_os_mutex_priority_recompute(mini_os_thread_t* thread);

/**
 * @brief Force-release all mutexes held by an exiting or deleted thread (kernel internal).
 * @param[in,out] thread Exiting/deleted thread.
 * @return MINI_OS_TRUE if at least one waiter woke (caller should yield), else MINI_OS_FALSE.
 * @note Waiters wake with MINI_OS_ERR_TIMEOUT and the unit is republished rather than
 *       handed over, since the protected state may be inconsistent. Does not yield.
 */
mini_os_bool_t mini_os_mutex_kill_held(mini_os_thread_t* thread);

#if MINI_OS_FIND_BY_NAME
/**
 * @brief Look up a mutex by name.
 * @param[in] name Mutex name.
 * @return Matching handle, or MINI_OS_NULL if not found.
 */
mini_os_mutex_t* mini_os_mutex_find_by_name(const char* name);
#endif
#if defined(__cplusplus)
}
#endif

#endif /* MUTEX_H */
