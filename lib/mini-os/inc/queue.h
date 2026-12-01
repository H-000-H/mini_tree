/**
 * @file queue.h
 * @author H-000-H
 * @brief Fixed-size FIFO message queue API
 * @copyright SPDX-License-Identifier: Apache-2.0
 */
#ifndef QUEUE_H
#define QUEUE_H
#if defined(__cplusplus)
extern "C"
{
#endif
#include <list.h>
#include <mini_config.h>
#include <obj.h>
#include <redef.h>
// clang-format off
typedef struct mini_os_queue mini_os_queue_t;

/** @brief Message queue descriptor (contiguous ring buffer of max_depth * msg_size bytes). */
struct mini_os_queue
{
    char             name[MINI_OS_QUEUE_NAME_LEN]; /**< NUL-terminated object name */
    mini_os_uint16_t msg_size;                     /**< Message payload size in bytes */
    mini_os_uint8_t  max_depth;                    /**< Capacity in messages */
    mini_os_uint8_t  depth;                        /**< Currently queued messages */
    mini_os_uint8_t  write_idx;                    /**< Next write slot index (wraps at max_depth) */
    mini_os_uint8_t  read_idx;                     /**< Next read slot index (wraps at max_depth) */
    mini_os_obj_t    obj;                          /**< Object lifecycle and reference count */
    void*            msg_base;                     /**< Contiguous message buffer (max_depth * msg_size bytes) */
    mini_os_list_t   send_list;                    /**< Senders blocked on a full queue */
    mini_os_list_t   receive_list;                 /**< Receivers blocked on an empty queue */
};
// clang-format on

/**
 * @brief Allocate a queue descriptor and message buffer on the heap.
 * @param[in] name Object name (MINI_OS_NULL for unnamed).
 * @param[in] msg_size Payload size per message in bytes (> 0).
 * @param[in] depth Maximum number of messages (> 0).
 * @return Queue handle, or MINI_OS_NULL on invalid arguments or allocation failure.
 */
mini_os_queue_t* mini_os_queue_create(const char* name, mini_os_uint16_t msg_size, mini_os_uint8_t depth);

/**
 * @brief Initialize a queue over caller-provided descriptor and message storage.
 * @param[in] name Object name (MINI_OS_NULL for unnamed).
 * @param[in] msg_size Payload size per message in bytes (> 0).
 * @param[in] depth Maximum number of messages (> 0).
 * @param[out] queue_buffer Caller-provided descriptor storage.
 * @param[out] msg_buffer Caller-provided message pool (>= depth * msg_size bytes).
 * @param[in] buffer_size Size of @p msg_buffer in bytes.
 * @return @p queue_buffer on success, or MINI_OS_NULL on invalid arguments or undersized buffer.
 */
mini_os_queue_t* mini_os_queue_create_static(const char* name, mini_os_uint16_t msg_size, mini_os_uint8_t depth, mini_os_queue_t* queue_buffer, void* msg_buffer, mini_os_size_t buffer_size);

/**
 * @brief Delete a heap-allocated queue.
 * @param[in] queue Target queue.
 * @return MINI_OS_OK, MINI_OS_ERR_INVAL, MINI_OS_ERR_NOTSUPP (static storage), or
 *         MINI_OS_ERR_REJECT (in-flight calls without kill enabled).
 * @note Descriptor and heap buffer are reclaimed when the last in-flight call exits.
 *       With kill enabled, blocked senders/receivers wake with MINI_OS_ERR_DEAD.
 */
mini_os_err_t mini_os_queue_delete(mini_os_queue_t* queue);

/**
 * @brief Delete a static queue (clears descriptor, leaves caller's msg_buffer untouched).
 * @param[in] queue Target static queue.
 * @return Same status codes as mini_os_queue_delete() (MINI_OS_ERR_NOTSUPP if heap-allocated).
 */
mini_os_err_t mini_os_queue_delete_static(mini_os_queue_t* queue);

/**
 * @brief Allow delete to abort blocked senders and receivers with MINI_OS_ERR_DEAD.
 * @param[in,out] queue Target queue.
 * @return MINI_OS_OK or MINI_OS_ERR_INVAL.
 */
mini_os_err_t mini_os_queue_enable_kill(mini_os_queue_t* queue);

/**
 * @brief Copy a message to the back of the queue.
 * @param[in] queue Target queue.
 * @param[in] msg Source buffer of msg_size bytes.
 * @param[in] timeout_tick 0 (non-blocking), MINI_OS_WAIT_FOREVER, or max ticks to block.
 * @return MINI_OS_OK, MINI_OS_ERR_INVAL, MINI_OS_ERR_AGAIN (full and timeout 0),
 *         MINI_OS_ERR_TIMEOUT, MINI_OS_ERR_DEAD (deleted while parked), or
 *         MINI_OS_ERR_REJECT (already destroyed).
 */
mini_os_err_t mini_os_queue_send(mini_os_queue_t* queue, const void* msg, mini_os_tick_t timeout_tick);

/**
 * @brief Pop the oldest message from the queue into @p msg.
 * @param[in] queue Target queue.
 * @param[out] msg Destination buffer of msg_size bytes.
 * @param[in] timeout_tick 0 (non-blocking), MINI_OS_WAIT_FOREVER, or max ticks to block.
 * @return MINI_OS_OK, MINI_OS_ERR_INVAL, MINI_OS_ERR_AGAIN (empty and timeout 0),
 *         MINI_OS_ERR_TIMEOUT, MINI_OS_ERR_DEAD (deleted while parked), or
 *         MINI_OS_ERR_REJECT (already destroyed).
 */
mini_os_err_t mini_os_queue_receive(mini_os_queue_t* queue, void* msg, mini_os_tick_t timeout_tick);

/**
 * @brief Non-blocking send from ISR context.
 * @param[in] queue Target queue.
 * @param[in] msg Source buffer of msg_size bytes.
 * @return MINI_OS_OK, MINI_OS_ERR_INVAL, or MINI_OS_ERR_AGAIN (full).
 * @note Defers context switch; call mini_os_schedule_yield_isr() before exiting the ISR.
 */
mini_os_err_t mini_os_queue_send_isr(mini_os_queue_t* queue, const void* msg);

/**
 * @brief Non-blocking receive from ISR context.
 * @param[in] queue Target queue.
 * @param[out] msg Destination buffer of msg_size bytes.
 * @return MINI_OS_OK, MINI_OS_ERR_INVAL, or MINI_OS_ERR_AGAIN (empty).
 * @note Defers context switch; call mini_os_schedule_yield_isr() before exiting the ISR.
 */
mini_os_err_t mini_os_queue_receive_isr(mini_os_queue_t* queue, void* msg);

/**
 * @brief Check whether a queue has no messages.
 * @param[in] queue Target queue.
 * @return MINI_OS_TRUE if empty, MINI_OS_FALSE otherwise (including NULL).
 */
mini_os_bool_t mini_os_queue_is_empty(mini_os_queue_t* queue);

/**
 * @brief Check whether a queue is at capacity.
 * @param[in] queue Target queue.
 * @return MINI_OS_TRUE if full, MINI_OS_FALSE otherwise (including NULL).
 */
mini_os_bool_t mini_os_queue_is_full(mini_os_queue_t* queue);

/**
 * @brief Return the number of messages currently queued.
 * @param[in] queue Target queue.
 * @return Queued message count (0 if NULL).
 */
mini_os_uint8_t mini_os_queue_get_depth(mini_os_queue_t* queue);

#if defined(__cplusplus)
}
#endif

#endif /* QUEUE_H */
