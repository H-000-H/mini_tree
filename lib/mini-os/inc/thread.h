/**
 * @file thread.h
 * @author H-000-H
 * @brief Thread management API
 * @note Single-core only.
 * @copyright SPDX-License-Identifier: Apache-2.0
 */
#ifndef MINI_OS_THREAD_H
#define MINI_OS_THREAD_H
#include <redef.h>
#if defined(__cplusplus)
extern "C"
{
#endif
#include <memory.h>
#include <list.h>
#include <mini_config.h>
#include <obj.h>
#include <redef.h>
struct mini_os_semaphore;
struct mini_os_mutex;
// clang-format off
typedef struct mini_os_thread mini_os_thread_t;

/**
 * @brief Thread lifecycle state
 */
typedef enum
{
    MINI_OS_THREAD_STATE_INIT,       /**< Initialized, not yet started */
    MINI_OS_THREAD_STATE_RUNNING,    /**< Currently executing on the CPU */
    MINI_OS_THREAD_STATE_READY,      /**< Runnable in ready queue */
    MINI_OS_THREAD_STATE_SUSPENDED,  /**< Explicitly suspended */
    MINI_OS_THREAD_STATE_BLOCKED,    /**< Waiting on time wheel and/or sync object */
    MINI_OS_THREAD_STATE_INVALID,    /**< Reclaimed or uninitialized TCB */
    MINI_OS_THREAD_STATE_TERMINATED, /**< Exited; awaiting join or idle reclamation */
} mini_os_thread_state_t;

#if MINI_OS_THREAD_EDF || MINI_OS_THREAD_DEADLINE
/**
 * @brief Thread scheduling policy
 */
typedef enum
{
    MINI_OS_SCHED_NORMAL = 0, /**< Fixed priority + FIFO / round-robin */
#if MINI_OS_THREAD_EDF
    MINI_OS_SCHED_EDF,        /**< Earliest-deadline-first within own priority level */
#endif
#if MINI_OS_THREAD_DEADLINE
    MINI_OS_SCHED_DEADLINE,   /**< Dedicated class above all priorities (global EDF + CBS) */
#endif
} mini_os_sched_policy_t;
#endif

/* Max nested in-flight sync-object references recorded on a parked TCB so
 * thread deletion can drop them (mutex_lock parks via its embedded semaphore). */
#define MINI_OS_THREAD_WAIT_REF_MAX 2u

/**
 * @brief Thread control block (TCB)
 */
struct mini_os_thread
{
    void*                 sp;                                     /**< Saved stack pointer (must be first field; read by port.S) */
    char                  thread_name[MINI_OS_THREADS_NAME_LEN];  /**< NUL-terminated name */
    mini_os_list_t        list_node;                              /**< Ready/running queue, time wheel, or defunct list node */
    mini_os_list_t        wait_node;                              /**< Sync-object wait list node */
    mini_os_list_t*       wait_list;                              /**< Sync wait list currently parked on (MINI_OS_NULL if none) */
    mini_os_bool_t        wait_status;                            /**< MINI_OS_TRUE if woken by event, MINI_OS_FALSE on timeout/cancel */
    mini_os_wait_ref_t    wait_refs[MINI_OS_THREAD_WAIT_REF_MAX]; /**< In-flight object references of parked sync calls (LIFO) */
    mini_os_uint8_t       wait_ref_depth;                         /**< Active entries in wait_refs */
    struct mini_os_mutex* wait_mutex;                             /**< Mutex currently blocked on (MINI_OS_NULL if none) */
    void (*entry)(void*);                                         /**< Entry function */
    void*                  param;                                 /**< Entry function argument */
    void*                  stack_addr;                            /**< Stack buffer base */
    mini_os_uint32_t       stack_size;                            /**< Stack size in bytes */
    mini_os_thread_state_t state;                                 /**< Lifecycle state */
    mini_os_err_t          err;                                   /**< Last error code */
    mini_os_uint8_t        priority;                              /**< Effective priority (0 = highest; may be boosted by PI) */
    mini_os_uint8_t        base_priority;                         /**< User-assigned priority before inheritance */
    mini_os_list_t         hold_list;                             /**< Held mutexes linked via mini_os_mutex::hold_node */
    mini_os_uint32_t       round;                                 /**< Remaining full time-wheel revolutions */
    mini_os_tick_t         resume_time;                           /**< Frozen delay ticks captured on suspend (0 if none) */
    mini_os_uint8_t        wheel_slot;                            /**< Time-wheel slot while parked; MINI_OS_TICK_WHEEL if unlinked */
    mini_os_user_data_t    user_data;                             /**< Opaque user word */
    void (*thread_cleanup)(void*);                                /**< Optional hook invoked by mini_os_thread_exit() */
    void*                  thread_cleanup_arg;                    /**< Argument passed to thread_cleanup */
#if MINI_OS_EVENT
    mini_os_uint32_t       wait_mask;                             /**< Expected event bits while parked on an event group */
#endif
#if MINI_OS_FIND_BY_NAME
    mini_os_list_t         g_list_node;                           /**< Global name-registry node */
#endif
#if MINI_OS_THREAD_EDF || MINI_OS_THREAD_DEADLINE
    mini_os_sched_policy_t sched_policy;                          /**< Scheduling policy (NORMAL / EDF / DEADLINE) */
    mini_os_tick_t         dl_deadline_time;                      /**< Own absolute deadline in ticks (0 = none) */
    mini_os_tick_t         dl_deadline_inherit;                   /**< Earliest deadline inherited via held mutexes (0 = none; promotes into DL class when MINI_OS_THREAD_DEADLINE is enabled) */
#endif
#if MINI_OS_THREAD_DEADLINE
    mini_os_tick_t            dl_run_time;                        /**< CBS CPU budget per period (ticks) */
    mini_os_tick_t            dl_budget;                          /**< Remaining budget in current period (ticks) */
    mini_os_uint32_t          dl_budget_frac;                     /**< Sub-tick budget spent (1/2^20 tick units) */
    mini_os_tick_t            dl_period;                          /**< Replenishment period (ticks) */
    mini_os_bool_t            dl_throttled;                       /**< MINI_OS_TRUE while throttled until next period */
    mini_os_bool_t            dl_job_done;                        /**< MINI_OS_TRUE once current job called mini_os_deadline_job_finish() */
    struct mini_os_semaphore* dl_activation;                      /**< Per-task semaphore waited on in mini_os_deadline_job_finish() */
    mini_os_uint32_t          dl_miss_count;                      /**< Cumulative missed deadlines */
    mini_os_uint32_t          dl_finish_count;                    /**< Cumulative completed jobs */
    mini_os_uint32_t          dl_throttle_count;                  /**< Cumulative CBS budget exhaustions */
    mini_os_list_t            dl_all_node;                        /**< Node in s_dl_all_list (tracks ready and blocked DL tasks alike) */
#endif
#if MINI_OS_TIME_SLICE
    mini_os_tick_t init_tick_num;                                 /**< Configured round-robin quantum in ticks (0 = unlimited) */
    mini_os_tick_t remain_tick;                                   /**< Remaining ticks in current quantum */
#endif
#if MINI_OS_THREAD_DETACH
    mini_os_bool_t            is_detach;                          /**< MINI_OS_TRUE if idle reaps corpse; MINI_OS_FALSE if pinned for join */
    mini_os_bool_t            is_joining;                         /**< MINI_OS_TRUE while a joiner is actively waiting */
    mini_os_bool_t            is_terminated;                      /**< MINI_OS_TRUE once exited */
    void*                     exit_retval;                        /**< Exit value passed to mini_os_thread_exit() */
    struct mini_os_semaphore* join_wait_sem;                      /**< Semaphore signaling exit to a joiner */
#endif
    // clang-format on
};

#if MINI_OS_THREAD_EDF || MINI_OS_THREAD_DEADLINE
/**
 * @brief Wrap-safe comparison of two absolute deadlines
 * @param[in] first First absolute deadline in ticks
 * @param[in] second Second absolute deadline in ticks
 * @return MINI_OS_TRUE if first is strictly earlier than second
 */
MINI_OS_STATIC_INLINE mini_os_bool_t mini_os_deadline_before(mini_os_tick_t first, mini_os_tick_t second) { return (mini_os_bool_t)((mini_os_int32_t)(first - second) < 0); }

/**
 * @brief Effective scheduling deadline (earlier of own and mutex-inherited deadline)
 * @param[in] thread Thread to query
 * @return Effective absolute deadline in ticks, or 0 if not deadline-scheduled
 * @note Kernel helper; read with interrupts disabled.
 */
MINI_OS_STATIC_INLINE mini_os_tick_t mini_os_thread_effective_deadline(const mini_os_thread_t* thread)
{
    if (thread->dl_deadline_inherit == 0)
        return thread->dl_deadline_time;
    if (thread->dl_deadline_time == 0)
        return thread->dl_deadline_inherit;
    return (mini_os_deadline_before(thread->dl_deadline_inherit, thread->dl_deadline_time) != MINI_OS_FALSE) ? thread->dl_deadline_inherit : thread->dl_deadline_time;
}
#endif /* MINI_OS_THREAD_EDF || MINI_OS_THREAD_DEADLINE */

#define MINI_OS_STACK_ALIGN_SIZE 8u                                                                            /**< Required stack alignment in bytes (Cortex-M AAPCS) */
#define MINI_OS_STACK_ALIGN_UP(x) (((x) + (MINI_OS_STACK_ALIGN_SIZE - 1u)) & ~(MINI_OS_STACK_ALIGN_SIZE - 1u)) /**< Round size up to MINI_OS_STACK_ALIGN_SIZE */

/**
 * @brief Allocate or validate an 8-byte-aligned thread stack
 * @param[in] size Requested stack size in bytes (> 0)
 * @param[in] stack Caller-supplied stack buffer (must be 8-byte aligned), or MINI_OS_NULL to heap-allocate
 * @param[out] out_aligned Receives size rounded up to MINI_OS_STACK_ALIGN_SIZE (0 on alignment failure)
 * @return 8-byte-aligned stack base on success, MINI_OS_NULL on invalid arguments or out of memory
 */
MINI_OS_STATIC_INLINE mini_os_uint32_t* mini_os_stack_create(mini_os_size_t size, mini_os_uint32_t* stack, mini_os_size_t* out_aligned)
{
    mini_os_size_t aligned;

    if (out_aligned == MINI_OS_NULL || size == 0u)
        return MINI_OS_NULL;

    aligned = MINI_OS_STACK_ALIGN_UP(size);
    *out_aligned = aligned;

    if (stack == MINI_OS_NULL)
        return (mini_os_uint32_t*)mini_os_calloc(1u, aligned);
    if (((mini_os_size_t)stack & (MINI_OS_STACK_ALIGN_SIZE - 1u)) != 0u)
    {
        *out_aligned = 0u;
        return MINI_OS_NULL;
    }
    return stack;
}

/**
 * @brief Create and start a heap-backed thread
 * @param[in] name Thread name (MINI_OS_NULL for empty)
 * @param[in] stack_size Stack size in bytes (rounded up to 8-byte alignment)
 * @param[in] priority Base priority (0 .. MINI_OS_PRIORITY - 1; 0 is highest)
 * @param[in] entry Thread entry function
 * @param[in] param Argument passed to entry
 * @return Thread handle on success, MINI_OS_NULL on invalid arguments or allocation failure
 * @note Starts immediately (INIT -> READY) and preempts the caller if higher priority.
 */
mini_os_thread_t* mini_os_thread_create(const char* name, mini_os_uint32_t stack_size, mini_os_uint8_t priority, void (*entry)(void*), void* param);

/**
 * @brief Delete a live heap-backed thread
 * @param[in] thread Thread to delete
 * @return MINI_OS_OK on success, MINI_OS_ERR_INVAL for NULL/running/terminated/invalid thread,
 *         MINI_OS_ERR_BUSY if pinned by a joiner
 * @note Force-releases any mutexes still held by the target (waking waiters with
 *       MINI_OS_ERR_TIMEOUT; guarded data may be inconsistent) and skips thread_cleanup.
 */
mini_os_err_t mini_os_thread_delete(mini_os_thread_t* thread);

/**
 * @brief Terminate the calling thread (never returns)
 * @param[in] retval Exit value retrievable via mini_os_thread_join()
 * @note Invoked automatically if entry returns. Runs thread_cleanup, force-releases held
 *       mutexes, wakes any joiner, and queues the TCB for reclamation by the idle thread.
 */
MINI_OS_NO_RETURN void mini_os_thread_exit(void* retval);

/**
 * @brief Create and start a thread over caller-provided storage
 * @param[in] name Thread name (MINI_OS_NULL for empty)
 * @param[in] stack_size Capacity of stack_buffer in bytes (rounded down to 8-byte alignment)
 * @param[in] priority Base priority (0 .. MINI_OS_PRIORITY - 1; 0 is highest)
 * @param[in] entry Thread entry function
 * @param[in] param Argument passed to entry
 * @param[in] stack_buffer 8-byte-aligned stack buffer
 * @param[in] task_buffer Caller-owned TCB storage
 * @return task_buffer on success, MINI_OS_NULL on invalid arguments
 * @note Call mini_os_thread_delete_static() before reusing stack_buffer or task_buffer.
 */
mini_os_thread_t* mini_os_thread_create_static(const char* name, mini_os_uint32_t stack_size, mini_os_uint8_t priority, void (*entry)(void*), void* param, mini_os_uint32_t* stack_buffer, mini_os_thread_t* task_buffer);

/**
 * @brief Delete a static thread and zero its caller-provided buffers
 * @param[in] thread Thread to delete (must equal task_buffer)
 * @param[in] stack_buffer Stack buffer passed to mini_os_thread_create_static()
 * @param[in] task_buffer TCB buffer passed to mini_os_thread_create_static()
 * @return MINI_OS_OK on success, MINI_OS_ERR_INVAL on NULL/mismatched/running/already-deleted target,
 *         MINI_OS_ERR_BUSY if pinned by a joiner
 * @note Safe on both live static threads and exited static corpses (queued in defunct list or
 *       already unlinked by idle); buffers may be reused immediately after MINI_OS_OK.
 */
mini_os_err_t mini_os_thread_delete_static(mini_os_thread_t* thread, mini_os_uint32_t* stack_buffer, mini_os_thread_t* task_buffer);

#if MINI_OS_FIND_BY_NAME
/**
 * @brief Find a live thread by name
 * @param[in] name NUL-terminated thread name
 * @return Matching live thread handle, or MINI_OS_NULL if not found
 */
mini_os_thread_t* mini_os_thread_find_by_name(const char* name);
#endif

/**
 * @brief Yield the CPU to the next ready thread at the same priority
 * @return MINI_OS_OK
 */
mini_os_err_t mini_os_thread_yield(void);

/**
 * @brief Suspend a thread
 * @param[in] thread Thread to suspend
 * @return MINI_OS_OK on success (or if already suspended), MINI_OS_ERR_INVAL if NULL,
 *         MINI_OS_ERR_BUSY if INIT/TERMINATED/INVALID
 * @note Freezes remaining ticks of a plain delay/throttle in resume_time; cancels any
 *       in-flight sync-object wait immediately so resume returns MINI_OS_ERR_TIMEOUT.
 */
mini_os_err_t mini_os_thread_suspend(mini_os_thread_t* thread);

/**
 * @brief Resume a suspended thread
 * @param[in] thread Thread to resume
 * @return MINI_OS_OK on success, MINI_OS_ERR_INVAL if NULL or not MINI_OS_THREAD_STATE_SUSPENDED
 * @note Re-parks in the time wheel if resume_time > 0; otherwise readies and preempts if higher priority.
 */
mini_os_err_t mini_os_thread_resume(mini_os_thread_t* thread);

/**
 * @brief Get the currently running thread
 * @return Current thread handle, or MINI_OS_NULL before scheduler start
 */
mini_os_thread_t* mini_os_thread_get_current(void);

/**
 * @brief Delay the calling thread for a relative number of ticks
 * @param[in] ticks Ticks to sleep (0 returns immediately)
 * @return MINI_OS_OK
 */
mini_os_err_t mini_os_thread_delay_tick(mini_os_uint32_t ticks);

/**
 * @brief Delay the calling thread for a relative number of milliseconds
 * @param[in] ms Milliseconds to sleep (converted via MINI_OS_MS_TO_TICK; 0 returns immediately)
 * @return MINI_OS_OK
 */
mini_os_err_t mini_os_thread_delay_ms(mini_os_uint32_t ms);

/**
 * @brief Delay the calling thread until an absolute tick count
 * @param[in] ticks Target absolute tick (wrap-safe; returns immediately if already reached)
 * @return MINI_OS_OK on success, MINI_OS_ERR_INVAL outside thread context
 */
mini_os_err_t mini_os_thread_delay_tick_until(mini_os_uint32_t ticks);

/**
 * @brief Set a thread's name
 * @param[in] thread Target thread
 * @param[in] name New name (truncated to MINI_OS_THREADS_NAME_LEN - 1; MINI_OS_NULL clears)
 * @return MINI_OS_OK on success, MINI_OS_ERR_INVAL if thread is MINI_OS_NULL
 */
mini_os_err_t mini_os_thread_set_name(mini_os_thread_t* thread, const char* name);

/**
 * @brief Copy a thread's NUL-terminated name into a caller buffer
 * @param[in] thread Target thread
 * @param[out] name Destination buffer
 * @param[in,out] name_len Buffer capacity in bytes on entry (> 0); copied length (excluding NUL) on return
 * @return MINI_OS_OK on success, MINI_OS_ERR_INVAL on NULL argument or zero capacity
 */
mini_os_err_t mini_os_thread_get_name(mini_os_thread_t* thread, char* name, mini_os_uint32_t* name_len);

/**
 * @brief Set a thread's base priority
 * @param[in] thread Target thread
 * @param[in] priority New base priority (< MINI_OS_PRIORITY)
 * @return MINI_OS_OK on success, MINI_OS_ERR_INVAL on NULL thread or out-of-range priority
 * @note Recomputes effective priority across held/waited mutexes (preserving active PI boosts)
 *       and triggers preemption if runnable ordering changes.
 */
mini_os_err_t mini_os_thread_set_priority(mini_os_thread_t* thread, mini_os_uint8_t priority);

/**
 * @brief Apply an effective priority without modifying base_priority
 * @param[in] thread Target thread
 * @param[in] priority Effective priority (< MINI_OS_PRIORITY)
 * @return MINI_OS_OK on success, MINI_OS_ERR_INVAL on NULL thread or out-of-range priority
 * @note Kernel helper for mutex priority inheritance; re-links runnable threads without yielding.
 */
mini_os_err_t mini_os_thread_priority_apply(mini_os_thread_t* thread, mini_os_uint8_t priority);

#if MINI_OS_THREAD_EDF || MINI_OS_THREAD_DEADLINE
/**
 * @brief Apply or clear a mutex-inherited deadline without modifying dl_deadline_time
 * @param[in] thread Target thread
 * @param[in] deadline Inherited absolute deadline in ticks, or 0 to clear
 * @return MINI_OS_OK on success, MINI_OS_ERR_INVAL if thread is MINI_OS_NULL
 * @note Kernel helper for mutex deadline inheritance; does not yield. With MINI_OS_THREAD_DEADLINE,
 *       a non-zero inherited deadline temporarily promotes non-DL holders into the DL ready queue.
 */
mini_os_err_t mini_os_thread_deadline_apply(mini_os_thread_t* thread, mini_os_tick_t deadline);
#endif /* MINI_OS_THREAD_EDF || MINI_OS_THREAD_DEADLINE */

/**
 * @brief Get a thread's effective priority
 * @param[in] thread Target thread
 * @param[out] priority Receives effective priority
 * @return MINI_OS_OK on success, MINI_OS_ERR_INVAL on NULL argument
 */
mini_os_err_t mini_os_thread_get_priority(mini_os_thread_t* thread, mini_os_uint8_t* priority);

/**
 * @brief Set a thread's round-robin time-slice quantum
 * @param[in] thread Target thread
 * @param[in] tick Quantum in ticks (0 = unlimited)
 * @return MINI_OS_OK on success, MINI_OS_ERR_INVAL on NULL thread or negative tick
 */
mini_os_err_t mini_os_thread_set_timeslice(mini_os_thread_t* thread, mini_os_tick_t tick);

/**
 * @brief Get a thread's configured time-slice quantum
 * @param[in] thread Target thread
 * @param[out] tick Receives quantum in ticks
 * @return MINI_OS_OK on success, MINI_OS_ERR_INVAL on NULL argument
 */
mini_os_err_t mini_os_thread_get_timeslice(mini_os_thread_t* thread, mini_os_tick_t* tick);

/**
 * @brief Get a thread's lifecycle state
 * @param[in] thread Target thread
 * @param[out] state Receives current state
 * @return MINI_OS_OK on success, MINI_OS_ERR_INVAL on NULL argument
 */
mini_os_err_t mini_os_thread_get_state(mini_os_thread_t* thread, mini_os_thread_state_t* state);

/**
 * @brief Set a thread's opaque user-data word
 * @param[in] thread Target thread
 * @param[in] user_data Value to store
 * @return MINI_OS_OK on success, MINI_OS_ERR_INVAL if thread is MINI_OS_NULL
 */
mini_os_err_t mini_os_thread_set_user_data(mini_os_thread_t* thread, mini_os_user_data_t user_data);

/**
 * @brief Get a thread's opaque user-data word
 * @param[in] thread Target thread
 * @param[out] user_data Receives stored value
 * @return MINI_OS_OK on success, MINI_OS_ERR_INVAL on NULL argument
 */
mini_os_err_t mini_os_thread_get_user_data(mini_os_thread_t* thread, mini_os_user_data_t* user_data);

/**
 * @brief Register or clear a thread exit cleanup callback
 * @param[in] thread Target thread
 * @param[in] cleanup Callback run in thread context on mini_os_thread_exit() (MINI_OS_NULL clears)
 * @param[in] arg Argument passed to cleanup
 * @return MINI_OS_OK on success, MINI_OS_ERR_INVAL if thread is MINI_OS_NULL
 * @note Not invoked when a thread is forcibly removed via mini_os_thread_delete().
 */
mini_os_err_t mini_os_thread_set_cleanup(mini_os_thread_t* thread, void (*cleanup)(void*), void* arg);

#if MINI_OS_THREAD_DETACH
/**
 * @brief Mark a thread joinable so idle does not reap its corpse before join/detach
 * @param[in] thread Target thread
 * @return MINI_OS_OK on success, MINI_OS_ERR_INVAL if NULL or already reclaimed
 * @note Threads start detached by default; call before the target can exit if joining later.
 */
mini_os_err_t mini_os_thread_set_joinable(mini_os_thread_t* thread);

/**
 * @brief Detach a thread so the idle reaper reclaims its corpse upon exit
 * @param[in] thread Target thread
 * @return MINI_OS_OK on success, MINI_OS_ERR_INVAL if NULL or reclaimed,
 *         MINI_OS_ERR_BUSY if a joiner is actively waiting
 */
mini_os_err_t mini_os_thread_detach(mini_os_thread_t* thread);

/**
 * @brief Wait for a thread to terminate and collect its exit value
 * @param[in] thread Thread to join
 * @param[out] thread_return Receives exit value (MINI_OS_NULL to discard)
 * @param[in] timeout_tick 0 to poll, MINI_OS_WAIT_FOREVER, or max ticks to wait
 * @return MINI_OS_OK on collection, MINI_OS_ERR_INVAL on NULL/reclaimed/self-join/ISR context,
 *         MINI_OS_ERR_BUSY if another joiner is waiting, MINI_OS_ERR_NOMEM on semaphore failure,
 *         MINI_OS_ERR_AGAIN on poll of live thread, MINI_OS_ERR_TIMEOUT on timeout
 * @note Single joiner only; call mini_os_thread_set_joinable() upfront if target may exit first.
 */
mini_os_err_t mini_os_thread_join(mini_os_thread_t* thread, void** thread_return, mini_os_tick_t timeout_tick);
#endif /* MINI_OS_THREAD_DETACH */

/**
 * @brief Get the idle thread handle
 * @return Idle thread handle, or MINI_OS_NULL before mini_os_thread_idle_create()
 */
mini_os_thread_t* mini_os_thread_get_idle_handle(void);

typedef void (*idle_hook_t)(void*);
/**
 * @brief Default idle loop (reap defunct threads, invoke hook, WFI); weak override point
 * @param[in] hook Optional callback invoked once per idle iteration
 * @param[in] param Argument passed to hook
 * @return Does not return under normal operation
 */
mini_os_err_t mini_os_thread_idle_hook(idle_hook_t hook, void* param);

/**
 * @brief Default idle thread entry function (weak override point)
 * @param[in] param Argument forwarded to mini_os_thread_idle_hook()
 */
void mini_os_thread_idle_entry(void* param);

#if MINI_OS_THREAD_DEADLINE
/**
 * @brief Create and start a heap-backed SCHED_DEADLINE thread (global EDF + CBS/GRUB)
 * @param[in] name Thread name (MINI_OS_NULL for empty)
 * @param[in] stack_size Stack size in bytes (rounded up to 8-byte alignment)
 * @param[in] deadline Relative deadline in ticks (runtime <= deadline <= period)
 * @param[in] period Replenishment period in ticks
 * @param[in] runtime CPU budget per period in ticks (> 0)
 * @param[in] entry Thread entry function
 * @param[in] parameter Argument passed to entry
 * @return Thread handle on success, MINI_OS_NULL on invalid params, admission failure, or OOM
 * @note Mandatory: the task loop must call mini_os_deadline_job_finish() at the end of each
 *       job (never use delay APIs for periodic waits). Deadlines are strictly periodic
 *       (initial now + deadline, then += dl_period per period; no dynamic postponement).
 */
mini_os_thread_t* mini_os_deadline_thread_create(const char* name, mini_os_uint32_t stack_size, mini_os_tick_t deadline, mini_os_tick_t period, mini_os_tick_t runtime, void (*entry)(void*), void* const parameter);

/**
 * @brief Create and start a SCHED_DEADLINE thread over caller-provided stack and TCB storage
 * @param[in] name Thread name (MINI_OS_NULL for empty)
 * @param[in] stack_size Capacity of stack_buffer in bytes (rounded down to 8-byte alignment)
 * @param[in] deadline Relative deadline in ticks (runtime <= deadline <= period)
 * @param[in] period Replenishment period in ticks
 * @param[in] runtime CPU budget per period in ticks (> 0)
 * @param[in] entry Thread entry function
 * @param[in] parameter Argument passed to entry
 * @param[in] stack_buffer 8-byte-aligned stack buffer
 * @param[in] task_buffer Caller-owned TCB storage
 * @return task_buffer on success, MINI_OS_NULL on invalid params, admission failure, or OOM
 * @note See mini_os_deadline_thread_create() for CBS/deadline semantics and mandatory
 *       mini_os_deadline_job_finish() usage. dl_activation is heap-allocated and freed
 *       on exit or mini_os_thread_delete_static().
 */
mini_os_thread_t* mini_os_deadline_thread_create_static(const char* name, mini_os_uint32_t stack_size, mini_os_tick_t deadline, mini_os_tick_t period, mini_os_tick_t runtime, void (*entry)(void*), void* const parameter,
                                                        mini_os_uint32_t* stack_buffer, mini_os_thread_t* task_buffer);

/**
 * @brief Renegotiate CBS runtime and/or period of a non-contending DL thread
 * @param[in] thread Target DL thread (must be BLOCKED or SUSPENDED)
 * @param[in] runtime New budget per period in ticks (0 keeps current; <= period)
 * @param[in] period New period in ticks (0 keeps current; >= runtime)
 * @return MINI_OS_OK on success, MINI_OS_ERR_INVAL on invalid params or non-DL thread,
 *         MINI_OS_ERR_BUSY if READY/RUNNING or admission cap exceeded (old reservation kept)
 * @note Takes effect at the next job boundary; current dl_deadline_time is unchanged.
 */
mini_os_err_t mini_os_deadline_thread_set_bandwidth(mini_os_thread_t* thread, mini_os_tick_t runtime, mini_os_tick_t period);

#endif /* MINI_OS_THREAD_DEADLINE */

#if MINI_OS_THREAD_EDF
/**
 * @brief Set or clear a same-priority EDF relative deadline on a non-DL thread
 * @param[in] thread Target NORMAL/EDF thread (MINI_OS_SCHED_DEADLINE rejected)
 * @param[in] deadline Relative deadline in ticks from now, or 0 to revert to MINI_OS_SCHED_NORMAL
 * @return MINI_OS_OK on success, MINI_OS_ERR_INVAL on NULL or SCHED_DEADLINE thread
 * @note Orders EDF threads by earliest deadline ahead of NORMAL peers within the same priority.
 */
mini_os_err_t mini_os_thread_set_deadline(mini_os_thread_t* thread, mini_os_tick_t deadline);

#endif /* MINI_OS_THREAD_EDF */

#if MINI_OS_THREAD_DEADLINE
/**
 * @brief Get cumulative deadline misses of a thread
 * @param[in] thread Target thread
 * @param[out] count Receives miss count (0 for non-DL threads)
 * @return MINI_OS_OK on success, MINI_OS_ERR_INVAL on NULL argument
 */
mini_os_err_t mini_os_thread_get_dl_miss_count(mini_os_thread_t* thread, mini_os_uint32_t* count);

/**
 * @brief Complete the current DL job and block until the next period boundary
 * @return MINI_OS_OK on success, MINI_OS_ERR_INVAL if caller is not a DL thread
 * @note Thread context only. Invokes finish hook (and miss hook if already past deadline),
 *       then sleeps on dl_activation until the period boundary refills budget and advances deadline.
 */
mini_os_err_t mini_os_deadline_job_finish(void);

/**
 * @brief Get cumulative completed jobs of a thread
 * @param[in] thread Target thread
 * @param[out] count Receives finish count (0 for non-DL threads)
 * @return MINI_OS_OK on success, MINI_OS_ERR_INVAL on NULL argument
 */
mini_os_err_t mini_os_thread_get_dl_finish_count(mini_os_thread_t* thread, mini_os_uint32_t* count);

/**
 * @brief Get cumulative CBS budget exhaustions (throttles) of a thread
 * @param[in] thread Target thread
 * @param[out] count Receives throttle count (0 for non-DL threads)
 * @return MINI_OS_OK on success, MINI_OS_ERR_INVAL on NULL argument
 * @note Every throttle parks the task until its deadline and therefore also incurs a deadline miss.
 */
mini_os_err_t mini_os_thread_get_dl_throttle_count(mini_os_thread_t* thread, mini_os_uint32_t* count);
#endif /* MINI_OS_THREAD_DEADLINE */

/**
 * @brief Create the idle thread at lowest priority (weak override point)
 */
void mini_os_thread_idle_create(void);
#if defined(__cplusplus)
}
#endif
#endif /* MINI_OS_THREAD_H */
