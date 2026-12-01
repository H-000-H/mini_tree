/**
 * @file event.h
 * @author H-000-H
 * @brief Event group API (32-bit flags, OR/WHOLE match modes)
 * @copyright SPDX-License-Identifier: Apache-2.0
 */
#ifndef EVENT_H
#define EVENT_H
#if defined(__cplusplus)
extern "C"
{
#endif
#include <list.h>
#include <memory.h>
#include <mini_config.h>
#include <obj.h>
#include <redef.h>
#include <thread.h>

#if MINI_OS_EVENT

typedef enum mini_os_event_type
{
    MINI_OS_EVENT_WHOLE_TYPE = 0,
    MINI_OS_EVENT_OR_TYPE,
} mini_os_event_type_t;
typedef struct mini_os_event_group mini_os_event_group_t;

/** @brief Event group descriptor (per-waiter mask is stored in TCB wait_mask). */
struct mini_os_event_group
{
    mini_os_uint32_t     event;         /**< Active 32-bit flag word */
    mini_os_list_t       wait_list;     /**< Threads blocked in wait() */
    mini_os_event_type_t event_type;    /**< Match mode: WHOLE (all bits) or OR (any bit) */
    mini_os_bool_t       is_auto_clear; /**< MINI_OS_TRUE to clear matched bits on wake */
    mini_os_obj_t        obj;           /**< Object lifecycle and reference count */
};

/**
 * @brief Allocate and initialize an event group (auto-clear enabled by default).
 * @param[in] event_id Initial flag word.
 * @param[in] type Match mode (MINI_OS_EVENT_WHOLE_TYPE or MINI_OS_EVENT_OR_TYPE).
 * @return Event group handle, or MINI_OS_NULL on allocation failure.
 */
mini_os_event_group_t* mini_os_event_group_create(mini_os_uint32_t event_id, mini_os_event_type_t type);

/**
 * @brief Initialize an event group over caller-provided storage (auto-clear enabled).
 * @param[out] event_group Caller-provided descriptor storage.
 * @param[in] event_id Initial flag word.
 * @param[in] type Match mode (MINI_OS_EVENT_WHOLE_TYPE or MINI_OS_EVENT_OR_TYPE).
 * @return @p event_group on success, or MINI_OS_NULL if NULL.
 */
mini_os_event_group_t* mini_os_event_group_create_static(mini_os_event_group_t* event_group, mini_os_uint32_t event_id, mini_os_event_type_t type);

/**
 * @brief Delete a heap-allocated event group.
 * @param[in] event_group Target event group.
 * @return MINI_OS_OK, MINI_OS_ERR_INVAL, MINI_OS_ERR_NOTSUPP (static storage), or
 *         MINI_OS_ERR_REJECT (in-flight calls without kill enabled).
 * @note Reclaimed when the last in-flight call exits. With kill enabled, parked
 *       waiters wake with MINI_OS_ERR_DEAD.
 */
mini_os_err_t mini_os_event_group_delete(mini_os_event_group_t* event_group);

/**
 * @brief Allow delete to abort parked waiters with MINI_OS_ERR_DEAD.
 * @param[in,out] event_group Target event group.
 * @return MINI_OS_OK or MINI_OS_ERR_INVAL.
 */
mini_os_err_t mini_os_event_group_enable_kill(mini_os_event_group_t* event_group);

/**
 * @brief Update event flags (WHOLE replaces, OR sets bits) and wake satisfied waiters.
 * @param[in,out] event_group Target event group.
 * @param[in] event Flag word to apply.
 * @return MINI_OS_OK, MINI_OS_ERR_INVAL, or MINI_OS_ERR_REJECT.
 */
mini_os_err_t mini_os_event_group_set(mini_os_event_group_t* event_group, mini_os_uint32_t event);

/**
 * @brief Update event flags from ISR context.
 * @param[in,out] event_group Target event group.
 * @param[in] event Flag word to apply.
 * @return Same status codes as mini_os_event_group_set().
 * @note Defers context switch; call mini_os_schedule_yield_isr() before exiting the ISR.
 */
mini_os_err_t mini_os_event_group_set_isr(mini_os_event_group_t* event_group, mini_os_uint32_t event);

/**
 * @brief Read current event flags.
 * @param[in] event_group Target event group.
 * @param[out] event Receives the current flag word.
 * @return MINI_OS_OK, MINI_OS_ERR_INVAL, or MINI_OS_ERR_REJECT.
 */
mini_os_err_t mini_os_event_group_get(mini_os_event_group_t* event_group, mini_os_uint32_t* event);

/**
 * @brief Clear specified event bits.
 * @param[in,out] event_group Target event group.
 * @param[in] event Bitmask of flags to clear.
 * @return MINI_OS_OK, MINI_OS_ERR_INVAL, or MINI_OS_ERR_REJECT.
 */
mini_os_err_t mini_os_event_group_clear(mini_os_event_group_t* event_group, mini_os_uint32_t event);

/**
 * @brief Enable or disable automatic clearing of matched bits on a successful wait.
 * @param[in,out] event_group Target event group.
 * @param[in] is_auto_clear MINI_OS_TRUE to consume matched bits, MINI_OS_FALSE to retain them.
 * @return MINI_OS_OK, MINI_OS_ERR_INVAL, or MINI_OS_ERR_REJECT.
 */
mini_os_err_t mini_os_event_group_set_auto_clear(mini_os_event_group_t* event_group, mini_os_bool_t is_auto_clear);

/**
 * @brief Wait for event flags matching @p mask.
 * @param[in,out] event_group Target event group.
 * @param[in] mask Non-zero bitmask to wait for (all bits in WHOLE mode, any bit in OR mode).
 * @param[in] timeout_tick 0 (non-blocking), MINI_OS_WAIT_FOREVER, or max ticks to block.
 * @param[out] out_event Optional pointer receiving matched bits of @p mask (may be MINI_OS_NULL).
 * @return MINI_OS_OK, MINI_OS_ERR_INVAL, MINI_OS_ERR_AGAIN (unmatched and timeout 0),
 *         MINI_OS_ERR_TIMEOUT, MINI_OS_ERR_DEAD (deleted while parked), or
 *         MINI_OS_ERR_REJECT (already destroyed).
 */
mini_os_err_t mini_os_event_group_wait(mini_os_event_group_t* event_group, mini_os_uint32_t mask, mini_os_tick_t timeout_tick, mini_os_uint32_t* out_event);

#endif /* MINI_OS_EVENT */

#if defined(__cplusplus)
}
#endif

#endif
