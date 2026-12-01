/**
 * @file semaphore.h
 * @author H-000-H
 * @brief Counting and binary semaphore API
 * @copyright SPDX-License-Identifier: Apache-2.0
 */
#ifndef SEM_H
#define SEM_H
#include "minierr.h"
#if defined(__cplusplus)
extern "C"
{
#endif
#include <list.h>
#include <obj.h>
#include <redef.h>
typedef struct mini_os_semaphore mini_os_semaphore_t;

/** @brief Semaphore descriptor. */
struct mini_os_semaphore
{
    char             name[MINI_OS_SEMAPHORE_NAME_LEN]; /**< NUL-terminated object name */
    mini_os_uint16_t count;                            /**< Available units */
    mini_os_uint16_t max_count;                        /**< Capacity (>= 1; 1 = binary) */
    mini_os_obj_t    obj;                              /**< Object lifecycle and reference count */
    mini_os_list_t   wait_list;                        /**< Threads blocked in take() */
#if MINI_OS_FIND_BY_NAME
    mini_os_list_t g_list_node; /**< Node in global name registry */
#endif
};

/**
 * @brief Collapse a counting semaphore into a binary one (max_count = 1).
 * @param[in,out] semaphore Target semaphore.
 * @return MINI_OS_OK, MINI_OS_ERR_INVAL, or MINI_OS_ERR_BUSY (units held or waiters parked).
 * @note Requires count == max_count so outstanding units are not lost when capacity shrinks.
 */
mini_os_err_t mini_os_semaphore_to_binary(mini_os_semaphore_t* semaphore);

/**
 * @brief Widen a binary semaphore into a counting one.
 * @param[in,out] semaphore Target binary semaphore (max_count == 1).
 * @param[in] max_count New capacity (>= 2).
 * @return MINI_OS_OK, MINI_OS_ERR_INVAL (NULL or max_count < 2), or MINI_OS_ERR_NOTSUPP (not binary).
 */
mini_os_err_t mini_os_semaphore_to_counting(mini_os_semaphore_t* semaphore, mini_os_uint16_t max_count);

/**
 * @brief Allocate and initialize a counting semaphore.
 * @param[in] name Object name (MINI_OS_NULL for unnamed).
 * @param[in] max_count Capacity (>= 1; 1 = binary).
 * @param[in] count Initial available units (<= max_count).
 * @return Semaphore handle, or MINI_OS_NULL on invalid arguments or allocation failure.
 */
mini_os_semaphore_t* mini_os_semaphore_create(const char* name, mini_os_uint16_t max_count, mini_os_uint16_t count);

/**
 * @brief Initialize a counting semaphore over caller-provided storage.
 * @param[in] name Object name (MINI_OS_NULL for unnamed).
 * @param[in] max_count Capacity (>= 1; 1 = binary).
 * @param[in] count Initial available units (<= max_count).
 * @param[out] semaphore Caller-provided descriptor storage.
 * @return @p semaphore on success, or MINI_OS_NULL on invalid arguments.
 */
mini_os_semaphore_t* mini_os_semaphore_create_static(const char* name, mini_os_uint16_t max_count, mini_os_uint16_t count, mini_os_semaphore_t* semaphore);

/**
 * @brief Allocate a binary semaphore initialized to available (count = 1, max_count = 1).
 * @param[in] name Object name (MINI_OS_NULL for unnamed).
 * @return Semaphore handle, or MINI_OS_NULL on allocation failure.
 */
mini_os_semaphore_t* mini_os_binary_semaphore_create(const char* name);

/**
 * @brief Initialize a binary semaphore (count = 1, max_count = 1) over caller-provided storage.
 * @param[in] name Object name (MINI_OS_NULL for unnamed).
 * @param[out] semaphore Caller-provided descriptor storage.
 * @return @p semaphore on success, or MINI_OS_NULL if NULL.
 */
mini_os_semaphore_t* mini_os_binary_semaphore_create_static(const char* name, mini_os_semaphore_t* semaphore);

/**
 * @brief Delete a heap-allocated semaphore.
 * @param[in] semaphore Target semaphore.
 * @return MINI_OS_OK, MINI_OS_ERR_INVAL, MINI_OS_ERR_NOTSUPP (static storage), or
 *         MINI_OS_ERR_REJECT (in-flight calls or parked waiters without kill enabled).
 * @note Reclaimed when the last in-flight call exits. With kill enabled, parked takers
 *       wake with MINI_OS_ERR_DEAD.
 */
mini_os_err_t mini_os_semaphore_delete(mini_os_semaphore_t* semaphore);

/**
 * @brief Delete a static semaphore (clears descriptor, never frees).
 * @param[in] semaphore Target static semaphore.
 * @return Same status codes as mini_os_semaphore_delete() (MINI_OS_ERR_NOTSUPP if heap-allocated).
 */
mini_os_err_t mini_os_semaphore_delete_static(mini_os_semaphore_t* semaphore);

/**
 * @brief Allow delete to abort parked takers with MINI_OS_ERR_DEAD.
 * @param[in,out] semaphore Target semaphore.
 * @return MINI_OS_OK or MINI_OS_ERR_INVAL.
 */
mini_os_err_t mini_os_semaphore_enable_kill(mini_os_semaphore_t* semaphore);

/**
 * @brief Acquire one unit from a semaphore.
 * @param[in] semaphore Target semaphore.
 * @param[in] timeout_tick 0 (non-blocking), MINI_OS_WAIT_FOREVER, or max ticks to block.
 * @return MINI_OS_OK, MINI_OS_ERR_INVAL, MINI_OS_ERR_AGAIN (empty and timeout 0),
 *         MINI_OS_ERR_TIMEOUT, MINI_OS_ERR_DEAD (deleted while parked), or
 *         MINI_OS_ERR_REJECT (already destroyed).
 * @note Woken takers receive the unit directly from give() without modifying count.
 */
mini_os_err_t mini_os_semaphore_take(mini_os_semaphore_t* semaphore, mini_os_tick_t timeout_tick);

/**
 * @brief Release one unit (hands directly to the oldest waiter, else increments count).
 * @param[in] semaphore Target semaphore.
 * @return MINI_OS_OK, MINI_OS_ERR_INVAL, or MINI_OS_ERR_BUSY (at max_count with no waiter).
 */
mini_os_err_t mini_os_semaphore_give(mini_os_semaphore_t* semaphore);

/**
 * @brief Release one unit from ISR context.
 * @param[in] semaphore Target semaphore.
 * @return Same status codes as mini_os_semaphore_give().
 * @note Defers context switch; call mini_os_schedule_yield_isr() before exiting the ISR.
 */
mini_os_err_t mini_os_semaphore_give_isr(mini_os_semaphore_t* semaphore);

/**
 * @brief Non-blocking take; equivalent to mini_os_semaphore_take(semaphore, 0).
 * @param[in] semaphore Target semaphore.
 * @return MINI_OS_OK, MINI_OS_ERR_INVAL, MINI_OS_ERR_AGAIN, or MINI_OS_ERR_REJECT.
 */
mini_os_err_t mini_os_semaphore_try_take(mini_os_semaphore_t* semaphore);

#if MINI_OS_FIND_BY_NAME
/**
 * @brief Look up a semaphore by name.
 * @param[in] name Semaphore name.
 * @return Matching handle, or MINI_OS_NULL if not found.
 */
mini_os_semaphore_t* mini_os_semaphore_find_by_name(const char* name);
#endif

/**
 * @brief Read the current unit count.
 * @param[in] semaphore Target semaphore.
 * @param[out] count Receives the current count.
 * @return MINI_OS_OK or MINI_OS_ERR_INVAL.
 */
mini_os_err_t mini_os_semaphore_get_count(mini_os_semaphore_t* semaphore, mini_os_uint16_t* count);

#if defined(__cplusplus)
}
#endif

#endif /* SEM_H */
