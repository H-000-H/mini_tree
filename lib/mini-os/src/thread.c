/**
 * @file thread.c
 * @author H-000-H
 * @brief Thread management functions
 * @copyright SPDX-License-Identifier: Apache-2.0
 */
#include <thread.h>

#include "minierr.h"
#include <list.h>
#include <memory.h>
#include <mini_config.h>
#include <mutex.h>
#include <port.h>
#include <redef.h>
#include <schedule.h>
#include <semaphore.h>
#if MINI_OS_FIND_BY_NAME
/** @brief Global registry of every thread, used by mini_os_thread_find_by_name() */
static mini_os_list_t g_threads_list;

/**
 * @brief Initialize the global thread registry (constructor, runs before main)
 * @note the list head becomes a self-referencing sentinel, so threads can be
 *       linked before the scheduler is up
 */
MINI_OS_CONSTRUCTOR(MINI_OS_FIND_BY_NAME_CONSTRUCTOR) void mini_os_global_list_init(void) { mini_os_list_init(&g_threads_list); }
#endif

/**
 * @brief Link a thread into the global by-name registry (no-op without
 *        MINI_OS_FIND_BY_NAME)
 * @note takes the IRQ lock itself (nests inside a caller's critical section);
 *       only called once the thread is about to be published, so no failure
 *       path ever has to unlink a node from a TCB it is about to free
 */
static void mini_os_thread_registry_add(mini_os_thread_t* thread)
{
#if MINI_OS_FIND_BY_NAME
    mini_os_irq_t irq = mini_os_irq_save();
    mini_os_list_tail(&thread->g_list_node, &g_threads_list);
    mini_os_irq_restore(irq);
#else
    (void)thread;
#endif
}

/**
 * @brief Unlink a thread from the global by-name registry (idempotent)
 * @note takes the IRQ lock itself; a self-referencing node is left alone
 */
static void mini_os_thread_registry_remove(mini_os_thread_t* thread)
{
#if MINI_OS_FIND_BY_NAME
    mini_os_irq_t irq = mini_os_irq_save();
    if (!mini_os_list_is_empty(&thread->g_list_node))
        mini_os_list_remove(&thread->g_list_node);
    mini_os_irq_restore(irq);
#else
    (void)thread;
#endif
}

/**
 * @brief Request a context switch when a ready thread now outranks the caller
 * @note safe both in thread context (trailing barrier makes the PendSV synchronous
 *       once interrupts are enabled) and inside a nested critical section (PendSV
 *       stays pending until the outermost mini_os_irq_restore); no-op before the
 *       scheduler started
 */
static void mini_os_thread_reschedule_if_preempted(void)
{
    (void)mini_os_schedule_yield_isr();
    mini_os_barrier();
}

/**
 * @brief Publish a fully initialized thread: registry + ready list + preempt check
 * @return MINI_OS_OK on success; the add() error otherwise (registry undone)
 * @note one critical section, so a failed start leaves no trace behind
 */
static mini_os_err_t mini_os_thread_start(mini_os_thread_t* thread)
{
    mini_os_err_t err;
    mini_os_irq_t irq = mini_os_irq_save();

    mini_os_thread_registry_add(thread);
    err = mini_os_add_thread_to_ready_running_list(thread);
    if (err != MINI_OS_OK)
        mini_os_thread_registry_remove(thread);
    mini_os_irq_restore(irq);
    if (err == MINI_OS_OK)
        mini_os_thread_reschedule_if_preempted();
    return err;
}

static void mini_os_thread_entry_wrapper(void* param);

/**
 * @brief Build the initial stack frame of a thread (Cortex-M exception frame)
 * @param[in] stack_buf stack base
 * @param[in] stack_size stack size in bytes
 * @param[in] param argument handed to the entry function through R0
 * @return the stack pointer to store in the TCB
 * @details the frame is what the port pops on the first switch: xPSR, PC (the
 *          entry wrapper, Thumb bit set), LR, R12-R1 and R0 = param, followed by
 *          R11-R4. With MINI_OS_ARCH_HAS_FPU && MINI_OS_USE_FPU one extra word
 *          is reserved below them as the "no s16-s31 saved yet" flag
 * @note the frame grows downwards from the stack top, so sp ends below every
 *       pushed register
 */
static void* mini_os_thread_stack_init(mini_os_uint8_t* stack_buf, mini_os_uint32_t stack_size, void* param)
{
    volatile mini_os_uint32_t* sp = (volatile mini_os_uint32_t*)(stack_buf + stack_size);
    *(--sp) = 0x01000000u;                                                         /**< xPSR */
    *(--sp) = (mini_os_uint32_t)(mini_os_size_t)mini_os_thread_entry_wrapper | 1u; /**< PC: wrapper (runs entry, then cleanup + exit) */
    *(--sp) = 0xFFFFFFFFu;                                                         /**< LR */
    *(--sp) = 0u;                                                                  /**< R12 */
    *(--sp) = 0u;                                                                  /**< R3 */
    *(--sp) = 0u;                                                                  /**< R2 */
    *(--sp) = 0u;                                                                  /**< R1 */
    *(--sp) = (mini_os_uint32_t)(mini_os_size_t)param;                             /**< R0: param entry */

    *(--sp) = 0u; /**< r11 */
    *(--sp) = 0u; /**< r10 */
    *(--sp) = 0u; /**< r9 */
    *(--sp) = 0u; /**< r8 */
    *(--sp) = 0u; /**< r7 */
    *(--sp) = 0u; /**< r6 */
    *(--sp) = 0u; /**< r5 */
    *(--sp) = 0u; /**< r4 */
#if MINI_OS_ARCH_HAS_FPU && MINI_OS_USE_FPU
    *(--sp) = 0u; /**< FPU flag: 0 = no s16-s31 saved yet */
#endif
    return (void*)sp;
}

/**
 * @brief Fill a thread control block over already-provided storage
 * @param[in] thread TCB to initialize (heap or caller storage)
 * @param[in] name thread name (MINI_OS_NULL = empty name)
 * @param[in] stack_size stack size in bytes (8-byte aligned, >= minimum)
 * @param[in] priority thread priority (< MINI_OS_PRIORITY)
 * @param[in] entry thread entry function
 * @param[in] param argument passed to entry
 * @param[in] stack_buffer stack storage (8-byte aligned)
 * @return MINI_OS_OK on success; MINI_OS_ERR_INVAL on any invalid argument
 * @details apart from the plain field copies the TCB is brought into a usable
 *          invariant: every list node is self-referencing (mini-os list
 *          convention), the thread is INIT, holds no mutex and waits on nothing,
 *          and the initial stack frame is built by
 *          mini_os_thread_stack_init()
 * @note with MINI_OS_THREAD_DETACH a thread is created detached: the idle
 *       thread reaps its corpse unless a joiner pins it
 */
static mini_os_err_t mini_os_thread_init(mini_os_thread_t* thread, const char* name, mini_os_size_t stack_size, mini_os_uint8_t priority, void (*entry)(void*), void* param, mini_os_uint32_t* stack_buffer)
{

    if (entry == MINI_OS_NULL || priority >= MINI_OS_PRIORITY || stack_size < MINI_OS_THREAD_MIN_STACK_SIZE || (stack_size & 7u) != 0u || stack_buffer == MINI_OS_NULL || ((mini_os_size_t)stack_buffer & 7u) != 0u || thread == MINI_OS_NULL)
        return MINI_OS_ERR_INVAL;

    /* thread name (bounded copy, always NUL-terminated) */
    mini_os_set_name(thread->thread_name, name, MINI_OS_THREADS_NAME_LEN);

    thread->entry = entry;
    thread->param = param;
    thread->stack_size = stack_size;
    thread->stack_addr = stack_buffer;
    thread->priority = priority;
    thread->base_priority = priority;
#if MINI_OS_FIND_BY_NAME
    /* linked into the registry only by mini_os_thread_start() */
    mini_os_list_init(&thread->g_list_node);
#endif

    thread->state = MINI_OS_THREAD_STATE_INIT;
    thread->err = MINI_OS_OK;

    thread->sp = mini_os_thread_stack_init((mini_os_uint8_t*)stack_buffer, stack_size, param);
    thread->round = 0;
    thread->resume_time = 0;
    thread->wheel_slot = (mini_os_uint8_t)MINI_OS_TICK_WHEEL;
#if MINI_OS_TIME_SLICE
    thread->remain_tick = 0;
    thread->init_tick_num = 0;
#endif

    /* list nodes must be self-referencing (mini-os list convention) */
    mini_os_list_init(&thread->list_node);
    mini_os_list_init(&thread->wait_node);
    mini_os_list_init(&thread->hold_list);
    thread->wait_list = MINI_OS_NULL;
    thread->wait_status = MINI_OS_TRUE;
    thread->wait_mutex = MINI_OS_NULL;
    thread->wait_ref_depth = 0u;
#if MINI_OS_EVENT
    thread->wait_mask = 0u;
#endif

    thread->thread_cleanup = MINI_OS_NULL;
    thread->thread_cleanup_arg = MINI_OS_NULL;
    thread->user_data = 0;

#if MINI_OS_THREAD_DETACH
    /* detach by default: idle reaps every corpse unless a joiner is involved */
    thread->is_detach = MINI_OS_TRUE;
    thread->is_joining = MINI_OS_FALSE;
    thread->is_terminated = MINI_OS_FALSE;
    thread->exit_retval = MINI_OS_NULL;
    thread->join_wait_sem = MINI_OS_NULL;
#endif

#if MINI_OS_THREAD_EDF || MINI_OS_THREAD_DEADLINE
    /* ordinary threads start as NORMAL with no deadline; the scheduler branches
     * read sched_policy on every switch, so it must never be garbage from the
     * heap. mini_os_deadline_thread_init() overrides this for DL threads. */
    thread->sched_policy = MINI_OS_SCHED_NORMAL;
    thread->dl_deadline_time = 0;
    thread->dl_deadline_inherit = 0;
#endif
#if MINI_OS_THREAD_DEADLINE
    thread->dl_run_time = 0;
    thread->dl_budget = 0;
    thread->dl_budget_frac = 0u;
    thread->dl_period = 0;
    thread->dl_throttled = MINI_OS_FALSE;
    thread->dl_job_done = MINI_OS_FALSE;
    thread->dl_activation = MINI_OS_NULL;
    thread->dl_miss_count = 0u;
    thread->dl_finish_count = 0u;
    thread->dl_throttle_count = 0u;
    mini_os_list_init(&thread->dl_all_node);
#endif

    return MINI_OS_OK;
}

#if MINI_OS_THREAD_DEADLINE
/**
 * @brief Release a DL thread's reservation on teardown (no-op for other policies)
 * @note the admission and running bandwidth live in the scheduler; this is the
 *       teardown side of mini_os_dl_bandwidth_reserve()
 */
static void mini_os_dl_thread_release(mini_os_thread_t* thread)
{
    if (thread == MINI_OS_NULL || thread->sched_policy != MINI_OS_SCHED_DEADLINE)
        return; /* not a DL task: nothing reserved, nothing linked */
    mini_os_dl_bandwidth_release(thread->dl_run_time, (mini_os_tick_t)thread->dl_period);
    mini_os_dl_all_list_remove(thread);
}

/**
 * @brief Free a DL thread's activation semaphore on teardown
 * @note the semaphore is heap owned even for a static thread; a NULL field is a
 *       no-op, which keeps the ordinary threads untouched
 */
static void mini_os_dl_activation_free(mini_os_thread_t* thread)
{
    if (thread != MINI_OS_NULL && thread->dl_activation != MINI_OS_NULL)
    {
        (void)mini_os_semaphore_delete(thread->dl_activation);
        thread->dl_activation = MINI_OS_NULL;
    }
}

/**
 * @brief Validate (runtime, deadline, period) against the Linux DL constraint
 * @return MINI_OS_TRUE when 0 < runtime <= deadline <= period
 */
static mini_os_bool_t mini_os_dl_params_valid(mini_os_tick_t runtime, mini_os_tick_t deadline, mini_os_tick_t period) { return (mini_os_bool_t)(runtime > 0 && deadline > 0 && period > 0 && runtime <= deadline && deadline <= period); }

/**
 * @brief Placeholder priority of a DL thread
 * @note the DL class is ordered by absolute deadline only (global EDF, like
 *       Linux SCHED_DEADLINE which ignores rt_priority), so a DL thread's TCB
 *       priority is never used for *selection*. It IS used by mutex priority
 *       inheritance though: a waiter's priority decides how far its blocker is
 *       boosted. The DL class sits above every priority level, so its equivalent
 *       priority is the highest one (0) -- with the lowest value a DL waiter
 *       could not boost its blocker at all. This mirrors Linux, where a DL task
 *       carries MAX_DL_PRIO-1, i.e. the most urgent priority.
 */
#define MINI_OS_DL_THREAD_PRIORITY ((mini_os_uint8_t)0)

/**
 * @brief Initialize the DL scheduling fields of a freshly created thread
 * @note the relative deadline argument becomes an absolute tick value, and the
 *       first period starts with a full budget (CBS)
 */
static mini_os_err_t mini_os_deadline_thread_init(mini_os_thread_t* thread, mini_os_tick_t dl_run_time, mini_os_tick_t dl_deadline, mini_os_tick_t dl_period)
{
    mini_os_tick_t now = 0;

    if (thread == MINI_OS_NULL)
        return MINI_OS_ERR_INVAL;
    (void)mini_os_get_tick(&now);
    thread->sched_policy = MINI_OS_SCHED_DEADLINE;
    thread->dl_run_time = dl_run_time;
    thread->dl_budget = dl_run_time;
    thread->dl_budget_frac = 0u;
    thread->dl_deadline_time = now + dl_deadline; /* relative deadline -> absolute */
    thread->dl_deadline_inherit = 0;
    thread->dl_period = dl_period;
    thread->dl_throttled = MINI_OS_FALSE;
    thread->dl_job_done = MINI_OS_FALSE;
    thread->dl_miss_count = 0u;
    thread->dl_finish_count = 0u;
    thread->dl_throttle_count = 0u;
    mini_os_dl_all_list_add(thread); /* visible to the tick sweep, ready or parked */
    return MINI_OS_OK;
}
#endif /* MINI_OS_THREAD_DEADLINE */

/** @brief Current thread TCB pointer, shared with the port assembly (port.c) */
mini_os_thread_t* mini_os_current_thread = MINI_OS_NULL;

/**
 * @brief Get the TCB of the running thread
 * @return current thread handle; MINI_OS_NULL before the scheduler started
 */
mini_os_thread_t* mini_os_thread_get_current(void) { return mini_os_current_thread; }

/** @brief Idle thread TCB, published by mini_os_thread_idle_create() */
static mini_os_thread_t* s_idle_thread = MINI_OS_NULL;

/**
 * @brief Get the idle thread handle
 * @return idle thread handle; MINI_OS_NULL before mini_os_thread_idle_create()
 *         succeeded
 */
mini_os_thread_t* mini_os_thread_get_idle_handle(void) { return s_idle_thread; }

/** @brief Corpses of terminated threads, drained (freed) by the idle thread */
static mini_os_list_t s_defunct_list;

/**
 * @brief Enqueue a terminated thread into the corpse queue
 * @param[in] thread thread that has just been marked TERMINATED
 * @note caller must hold the IRQ lock; lazy-inits the queue on first use;
 *       the corpse stays linked here until the idle thread reclaims it
 */
static void mini_os_defunct_list_insert(mini_os_thread_t* thread)
{
    if (s_defunct_list.next == MINI_OS_NULL)
        mini_os_list_init(&s_defunct_list); /* lazy init (constructor-free) */
    mini_os_list_tail(&thread->list_node, &s_defunct_list);
}

/**
 * @brief Run the user entry, then exit (exit runs the cleanup)
 * @param[in] param argument passed to the thread entry function
 * @note pushed as the initial PC so a returning entry is handled, not faulted
 */
static void mini_os_thread_entry_wrapper(void* param)
{
    mini_os_current_thread->entry(param);
    mini_os_thread_exit(MINI_OS_NULL);
}

/**
 * @brief Reclaim terminated threads (called from the idle thread)
 * @details takes one reclaimable corpse off the queue under the IRQ lock,
 *          marks it INVALID and unlinks it, then frees its join semaphore,
 *          stack and TCB with interrupts enabled again; repeats until no
 *          reclaimable corpse is left. Heap-backed memory goes back to the
 *          heap, caller-owned (static) memory is left untouched because
 *          mini_os_free() rejects non-heap pointers
 * @note a corpse still pinned for a join (is_detach == MINI_OS_FALSE) is
 *       skipped: the joiner reads exit_retval out of the TCB and unpins it when
 *       it is done
 * @note the frees run outside the critical section so the heap walk does not
 *       add to the interrupt latency; the INVALID mark keeps a racing
 *       delete from freeing the same TCB a second time
 */
static void mini_os_thread_defunct_execute(void)
{
    for (;;)
    {
        mini_os_thread_t*    dead = MINI_OS_NULL;
        mini_os_semaphore_t* join_sem = MINI_OS_NULL;
        mini_os_list_t*      node;
        mini_os_irq_t        irq = mini_os_irq_save();

        /* the head is zeroed until the first corpse arrives: never walk it then */
        if (s_defunct_list.next != MINI_OS_NULL)
        {
            for (node = s_defunct_list.next; node != &s_defunct_list; node = node->next)
            {
                mini_os_thread_t* corpse = mini_os_container_of(node, mini_os_thread_t, list_node);
#if MINI_OS_THREAD_DETACH
                if (corpse->is_detach == MINI_OS_FALSE)
                    continue; /* a joiner is still working with this TCB */
                join_sem = corpse->join_wait_sem;
                corpse->join_wait_sem = MINI_OS_NULL;
#endif
                dead = corpse;
                break;
            }
        }
        if (dead != MINI_OS_NULL)
        {
            mini_os_list_remove(&dead->list_node);
            mini_os_thread_registry_remove(dead);
            dead->state = MINI_OS_THREAD_STATE_INVALID; /* reclaimed: no API may touch it again */
        }
        mini_os_irq_restore(irq);

        if (dead == MINI_OS_NULL)
            return;
        if (join_sem != MINI_OS_NULL)
            (void)mini_os_semaphore_delete(join_sem);
        mini_os_free(dead->stack_addr);
        mini_os_free(dead);
    }
}

/**
 * @brief Terminate the current thread (never returns)
 * @param[in] retval exit value, retrievable by a joiner
 * @details running inside the dying thread's own context: it runs the cleanup
 *          registered with mini_os_thread_set_cleanup() (once), force-releases
 *          the mutexes it still owns, leaves the ready/running list, publishes
 *          the exit value, wakes a parked joiner and queues the corpse
 * @note the switch away is requested inside the critical section, so the
 *       PendSV is taken the moment interrupts are unmasked; the TCB and stack
 *       are freed later by the idle thread, never by this one
 */
MINI_OS_NO_RETURN void mini_os_thread_exit(void* retval)
{
    mini_os_thread_t* thread = mini_os_current_thread;
    void (*cleanup)(void*);
    mini_os_irq_t irq;

    if (thread == MINI_OS_NULL)
        while (1); /* fatal: exit called outside a thread */

    /* user cleanup: thread context, exactly once (also on an explicit exit) */
    cleanup = thread->thread_cleanup;
    thread->thread_cleanup = MINI_OS_NULL;
    if (cleanup != MINI_OS_NULL)
        cleanup(thread->thread_cleanup_arg);

#if MINI_OS_THREAD_DEADLINE
    /* only this thread parks on its activation semaphore, and it is running:
     * free it before masking interrupts */
    mini_os_dl_activation_free(thread);
#endif

    irq = mini_os_irq_save();

    /* a dying thread must not take its locks with it: force-release them so the
     * parked waiters fail with MINI_OS_ERR_TIMEOUT instead of waiting forever.
     * No yield here, the switch below covers the released waiters */
    (void)mini_os_mutex_kill_held(thread);

    /* a running thread is still linked in the ready/running list */
    mini_os_remove_thread_from_ready_running_list(thread);
#if MINI_OS_THREAD_DEADLINE
    mini_os_dl_thread_release(thread); /* a DL corpse no longer reserves bandwidth */
#endif

    thread->state = MINI_OS_THREAD_STATE_TERMINATED;
#if MINI_OS_THREAD_DETACH
    thread->is_terminated = MINI_OS_TRUE;
    thread->exit_retval = retval;
    if (thread->join_wait_sem != MINI_OS_NULL)
    {
        /* publish the exit: hands the unit to the oldest parked joiner, or keeps
         * it for a join that arrives after this thread is gone */
        (void)mini_os_semaphore_give(thread->join_wait_sem);
    }
#else
    (void)retval; /* join fields are compiled out without MINI_OS_THREAD_DETACH */
#endif

    /* corpse queue: reclaimed by the idle thread */
    mini_os_defunct_list_insert(thread);

    /* request the switch while still masked: no window in which this corpse
     * keeps running after it was published */
    (void)mini_os_schedule_yield();
    mini_os_irq_restore(irq);
    while (1)
    {
    }
}

/**
 * @brief Suspend a thread
 * @param[in] thread thread to suspend
 * @return MINI_OS_OK on success or when it is already SUSPENDED;
 *         MINI_OS_ERR_INVAL when thread is MINI_OS_NULL;
 *         MINI_OS_ERR_BUSY for an INIT, TERMINATED or INVALID thread
 * @details
 *  - a READY/RUNNING thread is unlinked from the ready/running list
 *  - a BLOCKED thread on a plain delay (or CBS throttle) keeps the remaining
 *    ticks frozen in resume_time; a sync-object wait (forever or timed) is
 *    canceled immediately (wait_status = MINI_OS_FALSE, resume_time = 0) so
 *    resuming returns MINI_OS_ERR_TIMEOUT without sleeping through the left-over
 *    timeout, and the owner of any mutex it waited on drops its boost
 *  - suspending the current thread triggers a context switch; dropping a mutex
 *    boost on the running thread checks for preemption as well
 */
mini_os_err_t mini_os_thread_suspend(mini_os_thread_t* thread)
{
    mini_os_bool_t recomputed = MINI_OS_FALSE;
    mini_os_irq_t  irq;

    if (thread == MINI_OS_NULL)
        return MINI_OS_ERR_INVAL;

    irq = mini_os_irq_save();
    if (thread->state == MINI_OS_THREAD_STATE_SUSPENDED)
    {
        mini_os_irq_restore(irq);
        return MINI_OS_OK;
    }
    if (thread->state == MINI_OS_THREAD_STATE_READY || thread->state == MINI_OS_THREAD_STATE_RUNNING)
    {
        mini_os_remove_thread_from_ready_running_list(thread);
    }
    else if (thread->state == MINI_OS_THREAD_STATE_BLOCKED)
    {
        if (thread->wait_list != MINI_OS_NULL)
        {
            mini_os_mutex_t* waited = thread->wait_mutex;

            /* Sync-object wait (forever or timed): cancel it outright so resume
             * wakes the thread straight into MINI_OS_ERR_TIMEOUT instead of
             * re-parking on an orphaned timeout countdown. */
            thread->resume_time = 0;
            if (waited != MINI_OS_NULL && thread->wait_list != &waited->semaphore.wait_list)
                waited = MINI_OS_NULL; /* stale back pointer: nothing to recompute */
            mini_os_list_remove(&thread->wait_node);
            thread->wait_list = MINI_OS_NULL;
            thread->wait_mutex = MINI_OS_NULL;   /* no longer parked on a mutex */
            thread->wait_status = MINI_OS_FALSE; /* the sync wait is canceled */
            if (waited != MINI_OS_NULL && waited->owner != MINI_OS_NULL)
            {
                /* same unwind as unlink_blocked: the owner must not keep the
                 * boost a suspended waiter justified */
                (void)mini_os_mutex_priority_recompute(waited->owner);
                recomputed = MINI_OS_TRUE;
            }
        }
        else
        {
            /* Plain delay or CBS throttle: freeze the remaining wheel countdown */
            thread->resume_time = (mini_os_tick_t)mini_os_wheel_remain(thread);
        }
        if (!mini_os_list_is_empty(&thread->list_node))
            mini_os_list_remove(&thread->list_node);
        thread->wheel_slot = (mini_os_uint8_t)MINI_OS_TICK_WHEEL;
        thread->round = 0;
    }
    else /**< INIT/TERMINATED/INVALID: nothing to detach, nothing to suspend */
    {
        mini_os_irq_restore(irq);
        return MINI_OS_ERR_BUSY;
    }

    thread->state = MINI_OS_THREAD_STATE_SUSPENDED;

    mini_os_irq_restore(irq);
    if (thread == mini_os_current_thread)
        (void)mini_os_schedule_yield();
    else if (recomputed != MINI_OS_FALSE)
        mini_os_thread_reschedule_if_preempted();
    return MINI_OS_OK;
}

/**
 * @brief Resume a suspended thread
 * @param[in] thread thread to resume
 * @return MINI_OS_OK on success; MINI_OS_ERR_INVAL when thread is MINI_OS_NULL
 *         or not SUSPENDED
 * @details
 *  - with a captured resume_time: re-parked in the time wheel (BLOCKED), the
 *    frozen delay continues
 *  - otherwise: put back into the ready/running list, preempting the caller
 *    immediately when the resumed thread outranks it
 */
mini_os_err_t mini_os_thread_resume(mini_os_thread_t* thread)
{
    mini_os_bool_t readied = MINI_OS_FALSE;
    mini_os_irq_t  irq;

    if (thread == MINI_OS_NULL)
        return MINI_OS_ERR_INVAL;

    irq = mini_os_irq_save();
    if (thread->state != MINI_OS_THREAD_STATE_SUSPENDED)
    {
        mini_os_irq_restore(irq);
        return MINI_OS_ERR_INVAL;
    }
    if (thread->resume_time > 0)
    {
        /* was wheel-suspended (plain delay or CBS throttle): re-park with the
         * exact remaining ticks */
        mini_os_wheel_insert(thread, (mini_os_uint32_t)thread->resume_time);
        thread->resume_time = 0;
    }
    else
    {
        /* suspended from the ready list or a canceled sync wait: back to ready */
        if (mini_os_add_thread_to_ready_running_list(thread) == MINI_OS_OK)
            readied = MINI_OS_TRUE;
    }
    mini_os_irq_restore(irq);
    if (readied != MINI_OS_FALSE)
        mini_os_thread_reschedule_if_preempted();
    return MINI_OS_OK;
}

/**
 * @brief Create a thread from heap memory
 * @param[in] name thread name (MINI_OS_NULL = empty name)
 * @param[in] stack_size stack size in bytes
 * @param[in] priority thread priority (< MINI_OS_PRIORITY)
 * @param[in] entry thread entry function
 * @param[in] param argument passed to entry
 * @return thread handle on success; MINI_OS_NULL on invalid arguments, out of
 *         memory, or when the thread could not be made ready
 * @details the TCB and the stack are allocated separately, so either allocation
 *          can fail independently; both are given back before any error return
 * @note the thread is made ready immediately (INIT -> READY), so it may start
 *       running before the creator returns
 */
mini_os_thread_t* mini_os_thread_create(const char* name, mini_os_uint32_t stack_size, mini_os_uint8_t priority, void (*entry)(void*), void* param)
{
    mini_os_thread_t* thread;
    mini_os_uint32_t* stack;
    mini_os_uint32_t  aligned;

    if (stack_size == 0 || priority >= MINI_OS_PRIORITY || !entry)
        return MINI_OS_NULL;
    /* heap stack: pad to the 8-byte granularity (we own the allocation) */
    aligned = (mini_os_uint32_t)MINI_OS_STACK_ALIGN_UP(stack_size);
    if (aligned < stack_size)
        return MINI_OS_NULL; /* the round-up wrapped */

    thread = (mini_os_thread_t*)mini_os_malloc(sizeof(mini_os_thread_t));
    if (thread == MINI_OS_NULL)
        return MINI_OS_NULL;

    stack = (mini_os_uint32_t*)mini_os_malloc(aligned);
    if (stack == MINI_OS_NULL)
    {
        mini_os_free(thread);
        return MINI_OS_NULL;
    }

    if (mini_os_thread_init(thread, name, aligned, priority, entry, param, stack) != MINI_OS_OK)
    {
        mini_os_free(stack);
        mini_os_free(thread);
        return MINI_OS_NULL;
    }
    /* auto-start: the thread becomes ready immediately */
    if (mini_os_thread_start(thread) != MINI_OS_OK)
    {
        mini_os_free(stack);
        mini_os_free(thread);
        return MINI_OS_NULL;
    }
    return thread;
}

/**
 * @brief Detach a BLOCKED thread from everywhere it is parked
 * @param[in] thread BLOCKED thread to detach (wheel and/or sync wait list)
 * @details leaves the sync-object wait list (clearing wait_list/wait_mutex, and
 *          recomputing the owner of the mutex it waited on, whose boost this
 *          waiter justified) and then the wheel slot, if it is in one
 * @note caller must hold the IRQ lock
 */
static void mini_os_thread_unlink_blocked(mini_os_thread_t* thread)
{
    if (thread->wait_list != MINI_OS_NULL)
    {
        mini_os_mutex_t* waited = thread->wait_mutex;

        if (waited != MINI_OS_NULL && thread->wait_list != &waited->semaphore.wait_list)
            waited = MINI_OS_NULL; /* stale back pointer: nothing to recompute */
        mini_os_list_remove(&thread->wait_node);
        thread->wait_list = MINI_OS_NULL;
        thread->wait_mutex = MINI_OS_NULL; /* no longer parked on a mutex */
        if (waited != MINI_OS_NULL && waited->owner != MINI_OS_NULL)
        {
            /* the boost this waiter justified goes away with it: recompute the
             * owner (and, through the wait chain, whoever the owner waits on) */
            (void)mini_os_mutex_priority_recompute(waited->owner);
        }
    }
    if (thread->wheel_slot < MINI_OS_TICK_WHEEL)
        (void)mini_os_wheel_remove(thread);
}

/**
 * @brief Gate and prepare a delete: reject what may not be deleted, detach
 *        the join semaphore
 * @param[in] thread delete target
 * @param[out] join_sem receives the join semaphore to delete once interrupts
 *             are enabled again (MINI_OS_NULL = none)
 * @return MINI_OS_OK when the delete may go on; MINI_OS_ERR_INVAL for the
 *         running thread or an already reclaimed TCB; MINI_OS_ERR_BUSY while a
 *         joiner has it pinned
 * @note caller must hold the IRQ lock: the state test and the teardown must be
 *       one atomic step, or the target could exit in between
 */
static mini_os_err_t mini_os_thread_delete_gate(mini_os_thread_t* thread, mini_os_semaphore_t** join_sem)
{
    *join_sem = MINI_OS_NULL;
    if (thread == mini_os_current_thread || thread->state == MINI_OS_THREAD_STATE_INVALID)
        return MINI_OS_ERR_INVAL;
#if MINI_OS_THREAD_DETACH
    if (thread->is_detach == MINI_OS_FALSE)
        return MINI_OS_ERR_BUSY; /* pinned by a joiner, the TCB must outlive the join */
    *join_sem = thread->join_wait_sem;
    thread->join_wait_sem = MINI_OS_NULL;
#endif
    return MINI_OS_OK;
}

/**
 * @brief Unlink a live (not yet terminated) thread from the scheduler
 * @return MINI_OS_TRUE when force-releasing its mutexes woke a waiter
 * @details unlinked from wherever it sits (ready/running list, or the wheel
 *          plus a sync wait list), its in-flight object references dropped,
 *          and every mutex it still owns force-released so the parked waiters
 *          fail with MINI_OS_ERR_TIMEOUT instead of blocking forever
 * @note caller must hold the IRQ lock
 */
static mini_os_bool_t mini_os_thread_teardown_live(mini_os_thread_t* thread)
{
    if (thread->state == MINI_OS_THREAD_STATE_READY || thread->state == MINI_OS_THREAD_STATE_RUNNING)
        mini_os_remove_thread_from_ready_running_list(thread);
    else if (thread->state == MINI_OS_THREAD_STATE_BLOCKED)
        mini_os_thread_unlink_blocked(thread);
    /* the target's parked calls can never return: drop their in-flight object
     * references, or the objects it waited on could never be deleted again */
    mini_os_sync_wait_ref_drop_all(thread);
    return mini_os_mutex_kill_held(thread);
}

/**
 * @brief Delete a thread and free its heap memory
 * @param[in] thread thread to delete
 * @return MINI_OS_OK on success; MINI_OS_ERR_INVAL for a NULL target, the
 *         running thread or an already terminated one; MINI_OS_ERR_BUSY while a
 *         joiner has the corpse pinned
 * @details the target is unlinked from wherever it sits (ready/running list or
 *          the wheel plus a sync wait list), then every mutex it still owns is
 *          force-released so the parked waiters fail with MINI_OS_ERR_TIMEOUT
 *          instead of blocking forever
 * @note every check runs under the IRQ lock, so a target that exits
 *       concurrently is seen as TERMINATED and left to the idle reaper
 * @note the guarded data may be left inconsistent by the force-release, so
 *       unlocking properly before the delete is still the preferred way.
 *       Deleting a thread that only waits for a mutex is safe: the owner drops
 *       the inherited boost when it releases
 */
mini_os_err_t mini_os_thread_delete(mini_os_thread_t* thread)
{
    mini_os_semaphore_t* join_sem;
#if MINI_OS_THREAD_DEADLINE
    mini_os_semaphore_t* dl_sem = MINI_OS_NULL;
#endif
    mini_os_bool_t       woken;
    mini_os_irq_t        irq;
    mini_os_err_t        err;

    if (thread == MINI_OS_NULL)
        return MINI_OS_ERR_INVAL;

    irq = mini_os_irq_save();
    if (thread->state == MINI_OS_THREAD_STATE_TERMINATED)
    {
        mini_os_irq_restore(irq);
        return MINI_OS_ERR_INVAL; /* TERMINATED heap threads are reclaimed by idle */
    }
    err = mini_os_thread_delete_gate(thread, &join_sem);
    if (err != MINI_OS_OK)
    {
        mini_os_irq_restore(irq);
        return err;
    }
    woken = mini_os_thread_teardown_live(thread);
#if MINI_OS_THREAD_DEADLINE
    dl_sem = thread->dl_activation;
    thread->dl_activation = MINI_OS_NULL;
    mini_os_dl_thread_release(thread); /* give the DL reservation back under IRQ lock */
#endif
    mini_os_thread_registry_remove(thread);
    thread->state = MINI_OS_THREAD_STATE_INVALID; /* a racing delete now fails */
    mini_os_irq_restore(irq);

    if (join_sem != MINI_OS_NULL)
        (void)mini_os_semaphore_delete(join_sem);
#if MINI_OS_THREAD_DEADLINE
    if (dl_sem != MINI_OS_NULL)
        (void)mini_os_semaphore_delete(dl_sem);
#endif
    mini_os_free(thread->stack_addr);
    mini_os_free(thread);
    if (woken != MINI_OS_FALSE)
        mini_os_thread_reschedule_if_preempted();
    return MINI_OS_OK;
}

/**
 * @brief Create a thread over caller-provided storage
 * @param[in] name thread name (MINI_OS_NULL = empty name)
 * @param[in] stack_size stack size in bytes
 * @param[in] priority thread priority (< MINI_OS_PRIORITY)
 * @param[in] entry thread entry function
 * @param[in] param argument passed to entry
 * @param[in] stack_buffer stack storage, already passed through
 *            mini_os_stack_create()
 * @param[in] task_buffer TCB storage (mini_os_thread_t)
 * @return thread handle on success; MINI_OS_NULL on invalid arguments or when
 *         the thread could not be made ready
 * @note nothing is freed on failure and nothing is freed on delete: the storage
 *       belongs to the caller and must outlive the thread
 */
mini_os_thread_t* mini_os_thread_create_static(const char* name, mini_os_uint32_t stack_size, mini_os_uint8_t priority, void (*entry)(void*), void* param, mini_os_uint32_t* stack_buffer, mini_os_thread_t* task_buffer)
{
    if (stack_size == 0 || priority >= MINI_OS_PRIORITY || !entry || !stack_buffer || !task_buffer)
        return MINI_OS_NULL;
    /* caller storage: never pad past the buffer, round the usable size down to
     * the 8-byte granularity instead (init rejects an unaligned base or a size
     * below MINI_OS_THREAD_MIN_STACK_SIZE) */
    stack_size &= ~(mini_os_uint32_t)(MINI_OS_STACK_ALIGN_SIZE - 1u);
    if (mini_os_thread_init(task_buffer, name, stack_size, priority, entry, param, stack_buffer) != MINI_OS_OK)
        return MINI_OS_NULL;
    /* auto-start: the thread becomes ready immediately */
    if (mini_os_thread_start(task_buffer) != MINI_OS_OK)
        return MINI_OS_NULL;
    return task_buffer;
}

/**
 * @brief Delete a statically created thread and scrub its caller storage
 * @param[in] thread thread to delete (must match task_buffer)
 * @param[in] stack_buffer stack storage handed to mini_os_thread_create_static()
 * @param[in] task_buffer TCB storage handed to mini_os_thread_create_static()
 * @return MINI_OS_OK on success; MINI_OS_ERR_INVAL on a NULL or mismatched
 *         argument, the running thread or an already deleted TCB;
 *         MINI_OS_ERR_BUSY while a joiner has the corpse pinned
 * @details handles every stage of a static thread's lifecycle so the caller can
 *          reclaim and reuse the storage deterministically without racing idle:
 *          - live thread: unlinked, mutexes force-released, reservation returned
 *          - TERMINATED corpse still in s_defunct_list: unlinked here so a
 *            subsequent create_static() over the same buffer cannot corrupt the
 *            corpse queue
 *          - corpse already unlinked by idle (state == INVALID, stack_addr still
 *            matching): storage wiped and marked consumed
 * @note the TCB and stack are zeroed after interrupts are unmasked, keeping the
 *       critical section O(1) in stack size
 */
mini_os_err_t mini_os_thread_delete_static(mini_os_thread_t* thread, mini_os_uint32_t* stack_buffer, mini_os_thread_t* task_buffer)
{
    mini_os_semaphore_t* join_sem = MINI_OS_NULL;
#if MINI_OS_THREAD_DEADLINE
    mini_os_semaphore_t* dl_sem = MINI_OS_NULL;
#endif
    mini_os_size_t       stack_size;
    mini_os_bool_t       woken = MINI_OS_FALSE;
    mini_os_irq_t        irq;

    if (!thread || !stack_buffer || !task_buffer || thread != task_buffer)
        return MINI_OS_ERR_INVAL;

    irq = mini_os_irq_save();
    if (thread == mini_os_current_thread || thread->stack_addr != stack_buffer || thread->stack_size == 0u)
    {
        mini_os_irq_restore(irq);
        return MINI_OS_ERR_INVAL; /* running thread, mismatched buffer, or already deleted */
    }
#if MINI_OS_THREAD_DETACH
    if (thread->is_detach == MINI_OS_FALSE)
    {
        mini_os_irq_restore(irq);
        return MINI_OS_ERR_BUSY; /* pinned by a joiner, the TCB must outlive the join */
    }
    join_sem = thread->join_wait_sem;
    thread->join_wait_sem = MINI_OS_NULL;
#endif

    if (thread->state == MINI_OS_THREAD_STATE_TERMINATED)
    {
        /* exited, idle has not reaped it yet: pull it out of s_defunct_list now */
        mini_os_list_remove(&thread->list_node);
        mini_os_thread_registry_remove(thread);
    }
    else if (thread->state != MINI_OS_THREAD_STATE_INVALID)
    {
        /* still live: full scheduler and mutex teardown */
        woken = mini_os_thread_teardown_live(thread);
#if MINI_OS_THREAD_DEADLINE
        dl_sem = thread->dl_activation;
        thread->dl_activation = MINI_OS_NULL;
        mini_os_dl_thread_release(thread);
#endif
        mini_os_thread_registry_remove(thread);
    }
    /* else state == INVALID with stack_addr == stack_buffer: idle already
     * unlinked the corpse, only the caller storage remains to be scrubbed */

    stack_size = thread->stack_size;
    thread->stack_addr = MINI_OS_NULL;
    thread->stack_size = 0u;
    thread->state = MINI_OS_THREAD_STATE_INVALID;
    mini_os_irq_restore(irq);

    if (join_sem != MINI_OS_NULL)
        (void)mini_os_semaphore_delete(join_sem);
#if MINI_OS_THREAD_DEADLINE
    if (dl_sem != MINI_OS_NULL)
        (void)mini_os_semaphore_delete(dl_sem);
#endif
    MINI_OS_MEMSET(task_buffer, 0, sizeof(mini_os_thread_t));
    MINI_OS_MEMSET(stack_buffer, 0, stack_size);
    if (woken != MINI_OS_FALSE)
        mini_os_thread_reschedule_if_preempted();
    return MINI_OS_OK;
}

#if MINI_OS_THREAD_DETACH
/**
 * @brief Pin a thread so its corpse is kept until mini_os_thread_join() or
 *        mini_os_thread_detach()
 * @param[in] thread thread to mark joinable
 * @return MINI_OS_OK on success; MINI_OS_ERR_INVAL when thread is MINI_OS_NULL
 *         or already reclaimed
 * @note threads start detached (is_detach = MINI_OS_TRUE); calling this before
 *       the target can exit prevents the idle reaper from freeing the TCB ahead
 *       of a later mini_os_thread_join()
 */
mini_os_err_t mini_os_thread_set_joinable(mini_os_thread_t* thread)
{
    mini_os_irq_t irq;

    if (thread == MINI_OS_NULL)
        return MINI_OS_ERR_INVAL;

    irq = mini_os_irq_save();
    if (thread->state == MINI_OS_THREAD_STATE_INVALID)
    {
        mini_os_irq_restore(irq);
        return MINI_OS_ERR_INVAL;
    }
    thread->is_detach = MINI_OS_FALSE;
    mini_os_irq_restore(irq);
    return MINI_OS_OK;
}

/**
 * @brief Detach a thread (hand its corpse back to the idle reaper)
 * @param[in] thread thread to detach
 * @return MINI_OS_OK on success; MINI_OS_ERR_INVAL when thread is MINI_OS_NULL
 *         or already reclaimed; MINI_OS_ERR_BUSY while a joiner is actively
 *         waiting in mini_os_thread_join()
 * @note threads are created detached, so the idle reaper collects them without
 *       this call; detaching is only needed to cancel mini_os_thread_set_joinable()
 *       or release a corpse a joiner abandoned
 */
mini_os_err_t mini_os_thread_detach(mini_os_thread_t* thread)
{
    mini_os_irq_t irq;

    if (thread == MINI_OS_NULL)
        return MINI_OS_ERR_INVAL;

    irq = mini_os_irq_save();
    if (thread->state == MINI_OS_THREAD_STATE_INVALID)
    {
        mini_os_irq_restore(irq);
        return MINI_OS_ERR_INVAL;
    }
    if (thread->is_joining != MINI_OS_FALSE)
    {
        mini_os_irq_restore(irq);
        return MINI_OS_ERR_BUSY; /* an active joiner still relies on the pin */
    }
    thread->is_detach = MINI_OS_TRUE;
    mini_os_irq_restore(irq);
    return MINI_OS_OK;
}

/**
 * @brief Join a thread: block until it terminates, then collect its return value
 * @param[in] thread thread to join
 * @param[out] thread_return buffer to store the thread return value in (MINI_OS_NULL = discard)
 * @param[in] timeout_tick 0 = poll, MINI_OS_WAIT_FOREVER = wait forever, otherwise
 *            the maximum number of ticks to wait
 * @return MINI_OS_OK when the thread terminated and the value was collected,
 *         MINI_OS_ERR_INVAL on a NULL/reclaimed target, a self-join or no thread context,
 *         MINI_OS_ERR_BUSY when another joiner is already waiting on the target,
 *         MINI_OS_ERR_NOMEM when the join semaphore could not be created,
 *         MINI_OS_ERR_AGAIN when timeout_tick is 0 and the target still runs,
 *         MINI_OS_ERR_TIMEOUT when a timed wait expired
 * @details a blocking join pins the target inside the very first critical
 *          section (before unmasking interrupts to allocate the semaphore), so
 *          neither mini_os_thread_delete() nor the idle reaper can reclaim the
 *          TCB under the joiner; a successful join unpins the corpse again, a
 *          timed-out or failed one restores the previous detach state
 * @note threads start detached by default: if the target may terminate and be
 *       reaped by idle before mini_os_thread_join() is called, mark it joinable
 *       upfront with mini_os_thread_set_joinable()
 */
mini_os_err_t mini_os_thread_join(mini_os_thread_t* thread, void** thread_return, mini_os_tick_t timeout_tick)
{
    mini_os_semaphore_t* fresh;
    mini_os_semaphore_t* wait_sem;
    mini_os_bool_t       owned_sem; /* TRUE: wait_sem was created here, not pre-installed */
    mini_os_bool_t       was_detach;
    mini_os_bool_t       terminated;
    mini_os_err_t        ret;
    void*                retval;
    mini_os_irq_t        irq;

    if (thread == MINI_OS_NULL || thread == mini_os_current_thread || mini_os_current_thread == MINI_OS_NULL)
        return MINI_OS_ERR_INVAL; /* invalid arg, self-join deadlock or no thread context */

    irq = mini_os_irq_save();
    if (thread->state == MINI_OS_THREAD_STATE_INVALID)
    {
        mini_os_irq_restore(irq);
        return MINI_OS_ERR_INVAL;
    }
    if (thread->is_joining != MINI_OS_FALSE)
    {
        mini_os_irq_restore(irq);
        return MINI_OS_ERR_BUSY; /* only one concurrent joiner is supported */
    }
    terminated = thread->is_terminated;
    retval = thread->exit_retval;
    if (terminated || timeout_tick == 0)
    {
        /* already exited or non-blocking poll: when terminated, release any
         * pre-installed joinable pin so the idle reaper can reclaim the corpse */
        if (terminated)
            thread->is_detach = MINI_OS_TRUE;
        mini_os_irq_restore(irq);
        if (!terminated)
            return MINI_OS_ERR_AGAIN;
        if (thread_return != MINI_OS_NULL)
            *thread_return = retval;
        return MINI_OS_OK;
    }
    /* Pin and claim the join slot BEFORE unmasking interrupts to allocate:
     * closes the race with mini_os_thread_delete(), idle reaping, and second joiners */
    was_detach = thread->is_detach;
    thread->is_detach = MINI_OS_FALSE;
    thread->is_joining = MINI_OS_TRUE;
    wait_sem = thread->join_wait_sem;
    owned_sem = MINI_OS_FALSE;
    mini_os_irq_restore(irq);

    if (wait_sem == MINI_OS_NULL)
    {
        fresh = mini_os_semaphore_create(MINI_OS_NULL, 1u, 0u);
        if (fresh == MINI_OS_NULL)
        {
            irq = mini_os_irq_save();
            thread->is_joining = MINI_OS_FALSE;
            thread->is_detach = was_detach;
            mini_os_irq_restore(irq);
            return MINI_OS_ERR_NOMEM;
        }
        irq = mini_os_irq_save();
        thread->join_wait_sem = fresh;
        wait_sem = fresh;
        owned_sem = MINI_OS_TRUE;
        terminated = thread->is_terminated;
        mini_os_irq_restore(irq);
    }
    else
    {
        terminated = MINI_OS_FALSE;
    }

    if (terminated)
        ret = MINI_OS_OK; /* died while the semaphore was being created, no give came */
    else
        ret = mini_os_semaphore_take(wait_sem, timeout_tick);

    irq = mini_os_irq_save();
    terminated = thread->is_terminated;
    retval = thread->exit_retval;
    thread->is_joining = MINI_OS_FALSE;
    if (ret == MINI_OS_OK || terminated)
    {
        /* collected: the corpse belongs to the idle reaper again */
        thread->is_detach = MINI_OS_TRUE;
    }
    else
    {
        thread->is_detach = was_detach; /* timed out: restore previous detach/joinable state */
    }
    mini_os_irq_restore(irq);

    if (ret != MINI_OS_OK && !terminated)
        return ret; /* take failed and the target is still alive */

#if MINI_OS_THREAD_DETACH
    /* Release the join semaphore this call created as soon as the corpse is
     * collected: the dying thread already gave it, so nothing references it
     * anymore. Leaving it to the idle reaper also works but keeps the block
     * resident until idle runs again, which shows up as apparent heap growth
     * when threads are created and joined back to back. */
    if (owned_sem != MINI_OS_FALSE)
    {
        irq = mini_os_irq_save();
        if (thread->join_wait_sem == wait_sem)
            thread->join_wait_sem = MINI_OS_NULL;
        mini_os_irq_restore(irq);
        (void)mini_os_semaphore_delete(wait_sem);
    }
#endif

    if (thread_return != MINI_OS_NULL)
        *thread_return = retval;
    return MINI_OS_OK;
}
#endif /* MINI_OS_THREAD_DETACH */

/**
 * @brief Yield the CPU to the next ready thread of the same priority
 * @return MINI_OS_OK always
 */
mini_os_err_t mini_os_thread_yield(void) { return mini_os_schedule_yield(); }

/**
 * @brief Delay the current thread for a number of ticks
 * @param[in] ticks delay length in ticks; 0 returns immediately
 * @return MINI_OS_OK always
 */
mini_os_err_t mini_os_thread_delay_tick(mini_os_uint32_t ticks)
{
    if (ticks == 0)
        return MINI_OS_OK;
    mini_os_schedule_delay(ticks);
    return MINI_OS_OK;
}

/**
 * @brief Delay the current thread for a number of milliseconds
 * @param[in] ms delay length in milliseconds; 0 returns immediately
 * @return MINI_OS_OK always
 * @note the value is converted with MINI_OS_MS_TO_TICK, so the real delay is
 *       rounded to whole ticks
 */
mini_os_err_t mini_os_thread_delay_ms(mini_os_uint32_t ms)
{
    if (ms == 0)
        return MINI_OS_OK;
    mini_os_schedule_delay(MINI_OS_MS_TO_TICK(ms));
    return MINI_OS_OK;
}

/**
 * @brief Delay the current thread until an absolute tick value
 * @param[in] ticks absolute tick value to delay until (0 is a valid wrap target)
 * @return MINI_OS_OK on success; MINI_OS_ERR_INVAL outside thread context
 * @note returns immediately when the target tick has already passed; the
 *       comparison is tick-wrap safe
 */
mini_os_err_t mini_os_thread_delay_tick_until(mini_os_uint32_t ticks)
{
    mini_os_uint32_t remain;

    if (mini_os_thread_get_current() == MINI_OS_NULL)
        return MINI_OS_ERR_INVAL; /* thread context only */

    remain = mini_os_tick_until(ticks);
    if (remain == 0u)
        return MINI_OS_OK; /* the target tick has already passed */
    mini_os_schedule_delay(remain);
    return MINI_OS_OK;
}

/**
 * @brief Set the name of a thread
 * @param[in] thread thread to rename
 * @param[in] name new name (bounded copy, always NUL-terminated; MINI_OS_NULL = empty)
 * @return MINI_OS_OK on success; MINI_OS_ERR_INVAL when thread is MINI_OS_NULL
 */
mini_os_err_t mini_os_thread_set_name(mini_os_thread_t* thread, const char* name)
{
    mini_os_irq_t irq;

    if (!thread)
        return MINI_OS_ERR_INVAL;
    irq = mini_os_irq_save();
    mini_os_set_name(thread->thread_name, name, MINI_OS_THREADS_NAME_LEN);
    mini_os_irq_restore(irq);
    return MINI_OS_OK;
}

/**
 * @brief Get the name of a thread
 * @param[in] thread thread to query
 * @param[out] name buffer receiving the NUL-terminated name
 * @param[in,out] name_len capacity of name in bytes on entry (must be > 0);
 *                receives the copied character count (without NUL) on return
 * @return MINI_OS_OK on success; MINI_OS_ERR_INVAL on a NULL argument or 0 capacity
 */
mini_os_err_t mini_os_thread_get_name(mini_os_thread_t* thread, char* name, mini_os_uint32_t* name_len)
{
    mini_os_uint32_t cap;
    mini_os_uint32_t max_chars;
    mini_os_uint32_t len = 0u;
    mini_os_irq_t    irq;

    if (!thread || !name || !name_len || *name_len == 0u)
        return MINI_OS_ERR_INVAL;

    cap = *name_len - 1u;
    max_chars = (mini_os_uint32_t)(MINI_OS_THREADS_NAME_LEN - 1);
    if (cap > max_chars)
        cap = max_chars;

    irq = mini_os_irq_save();
    while (len < cap && thread->thread_name[len] != '\0')
    {
        name[len] = thread->thread_name[len];
        len++;
    }
    mini_os_irq_restore(irq);
    name[len] = '\0';
    *name_len = len;
    return MINI_OS_OK;
}

/**
 * @brief Apply an effective priority without touching the base priority
 * @param[in] thread thread to re-link
 * @param[in] priority effective priority to apply
 * @return MINI_OS_OK on success; MINI_OS_ERR_INVAL when thread is MINI_OS_NULL
 *         or priority is out of range
 * @details a READY/RUNNING thread is re-linked because the ready list is indexed
 *          by priority: the node is removed, the field is changed, the state is
 *          temporarily SUSPENDED (remove leaves it alone and add refuses
 *          READY/RUNNING), the thread is added back and RUNNING is restored when
 *          add() demoted it to READY
 * @note kernel API for mutex priority inheritance: base_priority is left alone,
 *       so the next recompute can still derive the boost from it, and no yield
 *       is triggered here (mutex unlock must hand off its semaphore first)
 * @note BLOCKED/SUSPENDED threads only change the field: wait lists are FIFO and
 *       the time wheel is priority-agnostic
 */
mini_os_err_t mini_os_thread_priority_apply(mini_os_thread_t* thread, mini_os_uint8_t priority)
{
    mini_os_thread_state_t state;
    mini_os_irq_t          irq;

    if (!thread || priority >= MINI_OS_PRIORITY)
        return MINI_OS_ERR_INVAL;

    irq = mini_os_irq_save();
    if (priority == thread->priority)
    {
        mini_os_irq_restore(irq);
        return MINI_OS_OK;
    }
    state = thread->state;
    if (state == MINI_OS_THREAD_STATE_READY || state == MINI_OS_THREAD_STATE_RUNNING)
    {
        /* re-link: the ready list is indexed by priority, so the bitmap and
         * list head would go stale if the field changed in place */
        (void)mini_os_remove_thread_from_ready_running_list(thread);
        thread->priority = priority;
        /* remove() leaves the state alone and add() refuses READY/RUNNING
         * threads, so mark it off-list for the re-link; interrupts are off here,
         * nobody can observe the transient state */
        thread->state = MINI_OS_THREAD_STATE_SUSPENDED;
        (void)mini_os_add_thread_to_ready_running_list(thread);
        if (state == MINI_OS_THREAD_STATE_RUNNING)
            thread->state = MINI_OS_THREAD_STATE_RUNNING; /* add() demoted to READY */
    }
    else
    {
        /* BLOCKED/SUSPENDED: wait lists are FIFO and the wheel is
         * priority-agnostic, only the field changes */
        thread->priority = priority;
    }
    mini_os_irq_restore(irq);
    return MINI_OS_OK;
}

#if MINI_OS_THREAD_EDF || MINI_OS_THREAD_DEADLINE
/**
 * @brief Apply an effective (inherited) deadline without touching the thread's
 *        own deadline
 * @param[in] thread thread to re-link
 * @param[in] deadline earliest deadline inherited through the mutexes the thread
 *            holds, or 0 to drop the inheritance
 * @return MINI_OS_OK on success; MINI_OS_ERR_INVAL when thread is MINI_OS_NULL
 * @details a READY/RUNNING thread whose list position depends on the deadline is
 *          re-linked so the change takes effect at once: the node is unlinked
 *          with the old value (it decides which list the node sits on, the DL
 *          global list or a priority level), the field is changed, the state is
 *          temporarily SUSPENDED (remove leaves it alone and add refuses
 *          READY/RUNNING), the thread is added back and RUNNING is restored when
 *          add() demoted it to READY. A BLOCKED/SUSPENDED thread only changes the
 *          field and is inserted in the right place when it wakes
 * @note in a MINI_OS_THREAD_DEADLINE build the change also moves the thread in
 *       and out of the DL class: a non-DL holder with an inherited deadline is
 *       scheduled like a DL task at that deadline (see
 *       mini_os_dl_scheduled()), which is what actually bounds the blocking of a
 *       DL waiter -- a plain priority boost cannot, because the DL class outranks
 *       every priority level
 * @note kernel API for mutex deadline inheritance: dl_deadline_time is left
 *       alone, so the CBS period boundary, throttling and job finish keep
 *       working on the thread's own deadline; the inherited value only moves the
 *       thread earlier in the deadline ordering (it can never delay its own
 *       deadline). Interrupts are masked across the whole re-link, so nobody
 *       observes the transient state
 */
mini_os_err_t mini_os_thread_deadline_apply(mini_os_thread_t* thread, mini_os_tick_t deadline)
{
    mini_os_thread_state_t state;
    mini_os_irq_t          irq;
    mini_os_bool_t         relink;

    if (thread == MINI_OS_NULL)
        return MINI_OS_ERR_INVAL;

    irq = mini_os_irq_save();
    if (thread->dl_deadline_inherit == deadline)
    {
        mini_os_irq_restore(irq);
        return MINI_OS_OK;
    }
    state = thread->state;
#if MINI_OS_THREAD_DEADLINE
    /* ordered by deadline while it is a DL task, already promoted into the DL
     * class, or being promoted now; a plain NORMAL thread with no deadline is
     * not, so it is left in place (re-linking would rotate its FIFO slot) */
    relink = (mini_os_bool_t)(thread->sched_policy != MINI_OS_SCHED_NORMAL || thread->dl_deadline_inherit != 0 || deadline != 0);
#else /* EDF only: only an EDF thread is ordered by deadline within its level */
    relink = (mini_os_bool_t)(thread->sched_policy == MINI_OS_SCHED_EDF);
#endif

    if (relink != MINI_OS_FALSE && (state == MINI_OS_THREAD_STATE_READY || state == MINI_OS_THREAD_STATE_RUNNING))
    {
        (void)mini_os_remove_thread_from_ready_running_list(thread);
        thread->dl_deadline_inherit = deadline;
        thread->state = MINI_OS_THREAD_STATE_SUSPENDED;
        (void)mini_os_add_thread_to_ready_running_list(thread);
        if (state == MINI_OS_THREAD_STATE_RUNNING)
            thread->state = MINI_OS_THREAD_STATE_RUNNING; /* add() demoted to READY */
    }
    else
    {
        /* BLOCKED/SUSPENDED: only the field changes, the wake path inserts it in
         * the right list; NORMAL without a deadline: no position to fix */
        thread->dl_deadline_inherit = deadline;
    }
    mini_os_irq_restore(irq);
    return MINI_OS_OK;
}
#endif /* MINI_OS_THREAD_EDF || MINI_OS_THREAD_DEADLINE */

/**
 * @brief Set the base priority of a thread
 * @param[in] thread thread to configure
 * @param[in] priority new base priority (< MINI_OS_PRIORITY)
 * @return MINI_OS_OK on success; MINI_OS_ERR_INVAL when thread is MINI_OS_NULL
 *         or priority is out of range
 * @details the effective priority is not simply the new base: a thread holding
 *          mutexes keeps the boost its waiters still require, and a thread
 *          blocked on a mutex pushes the change on to that mutex's owner; when
 *          the new effective ordering outranks the running thread, a context
 *          switch is triggered immediately
 */
mini_os_err_t mini_os_thread_set_priority(mini_os_thread_t* thread, mini_os_uint8_t priority)
{
    mini_os_err_t err;
    mini_os_irq_t irq;

    if (!thread || priority >= MINI_OS_PRIORITY)
        return MINI_OS_ERR_INVAL;

    irq = mini_os_irq_save();
    thread->base_priority = priority;
    mini_os_irq_restore(irq);

    /* the effective priority is not simply the new base: a thread holding
     * mutexes keeps the boost its waiters still require, and a thread blocked
     * on a mutex pushes the change on to that mutex's owner */
    err = mini_os_mutex_priority_recompute(thread);
    if (err == MINI_OS_OK)
        mini_os_thread_reschedule_if_preempted();
    return err;
}

/**
 * @brief Get the effective priority of a thread
 * @param[in] thread thread to query
 * @param[out] priority receives the effective priority (inheritance included)
 * @return MINI_OS_OK on success; MINI_OS_ERR_INVAL on a NULL argument
 */
mini_os_err_t mini_os_thread_get_priority(mini_os_thread_t* thread, mini_os_uint8_t* priority)
{
    if (!thread || !priority)
        return MINI_OS_ERR_INVAL;
    *priority = thread->priority;
    return MINI_OS_OK;
}

/**
 * @brief Get the state of a thread
 * @param[in] thread thread to query
 * @param[out] state receives the current thread state
 * @return MINI_OS_OK on success; MINI_OS_ERR_INVAL on a NULL argument
 */
mini_os_err_t mini_os_thread_get_state(mini_os_thread_t* thread, mini_os_thread_state_t* state)
{
    if (!thread || !state)
        return MINI_OS_ERR_INVAL;
    *state = thread->state;
    return MINI_OS_OK;
}

/**
 * @brief Set the user data word of a thread
 * @param[in] thread thread to configure
 * @param[in] user_data value to store
 * @return MINI_OS_OK on success; MINI_OS_ERR_INVAL when thread is MINI_OS_NULL
 */
mini_os_err_t mini_os_thread_set_user_data(mini_os_thread_t* thread, mini_os_user_data_t user_data)
{
    if (!thread)
        return MINI_OS_ERR_INVAL;
    thread->user_data = user_data;
    return MINI_OS_OK;
}

/**
 * @brief Get the user data word of a thread
 * @param[in] thread thread to query
 * @param[out] user_data receives the stored value
 * @return MINI_OS_OK on success; MINI_OS_ERR_INVAL on a NULL argument
 */
mini_os_err_t mini_os_thread_get_user_data(mini_os_thread_t* thread, mini_os_user_data_t* user_data)
{
    if (!thread || !user_data)
        return MINI_OS_ERR_INVAL;
    *user_data = thread->user_data;
    return MINI_OS_OK;
}

/**
 * @brief Set the cleanup function of a thread
 * @param[in] thread thread to configure
 * @param[in] cleanup function run inside mini_os_thread_exit() (MINI_OS_NULL = clear)
 * @param[in] arg argument passed to cleanup
 * @return MINI_OS_OK on success; MINI_OS_ERR_INVAL when thread is MINI_OS_NULL
 */
mini_os_err_t mini_os_thread_set_cleanup(mini_os_thread_t* thread, void (*cleanup)(void*), void* arg)
{
    mini_os_irq_t irq;

    if (!thread)
        return MINI_OS_ERR_INVAL;
    irq = mini_os_irq_save();
    thread->thread_cleanup = cleanup;
    thread->thread_cleanup_arg = (cleanup != MINI_OS_NULL) ? arg : MINI_OS_NULL;
    mini_os_irq_restore(irq);
    return MINI_OS_OK;
}

#if MINI_OS_THREAD_DEADLINE
mini_os_thread_t* mini_os_deadline_thread_create(const char* name, mini_os_uint32_t stack_size, mini_os_tick_t deadline, mini_os_tick_t period, mini_os_tick_t runtime, void (*entry)(void*), void* const parameter)
{
    mini_os_thread_t* thread;
    mini_os_uint32_t* stack;
    mini_os_uint32_t  aligned;

    if (stack_size == 0 || !entry)
        return MINI_OS_NULL;
    if (mini_os_dl_params_valid(runtime, deadline, period) == MINI_OS_FALSE)
        return MINI_OS_NULL; /* Linux constraint: 0 < runtime <= deadline <= period */
    aligned = (mini_os_uint32_t)MINI_OS_STACK_ALIGN_UP(stack_size);
    if (aligned < stack_size)
        return MINI_OS_NULL; /* the round-up wrapped */

    thread = (mini_os_thread_t*)mini_os_malloc(sizeof(mini_os_thread_t));
    if (thread == MINI_OS_NULL)
        return MINI_OS_NULL;

    stack = (mini_os_uint32_t*)mini_os_malloc(aligned);
    if (stack == MINI_OS_NULL)
    {
        mini_os_free(thread);
        return MINI_OS_NULL;
    }

    if (mini_os_thread_init(thread, name, aligned, MINI_OS_DL_THREAD_PRIORITY, entry, parameter, stack) != MINI_OS_OK)
    {
        mini_os_free(stack);
        mini_os_free(thread);
        return MINI_OS_NULL;
    }
    /* per-task activation semaphore: mini_os_deadline_job_finish() blocks on it
     * until the thread time wheel releases the wait at the period boundary */
    thread->dl_activation = mini_os_semaphore_create(MINI_OS_NULL, 1u, 0u);
    if (thread->dl_activation == MINI_OS_NULL)
    {
        mini_os_free(stack);
        mini_os_free(thread);
        return MINI_OS_NULL;
    }
    if (mini_os_deadline_thread_init(thread, runtime, deadline, period) != MINI_OS_OK)
    {
        mini_os_dl_activation_free(thread);
        mini_os_free(stack);
        mini_os_free(thread);
        return MINI_OS_NULL;
    }
    /* admission control + publish under the IRQ lock so s_dl_this_bw is atomic */
    {
        mini_os_irq_t irq = mini_os_irq_save();

        if (mini_os_dl_bandwidth_reserve(runtime, period) != MINI_OS_OK)
        {
            mini_os_irq_restore(irq);
            mini_os_dl_activation_free(thread);
            mini_os_free(stack);
            mini_os_free(thread);
            return MINI_OS_NULL;
        }
        mini_os_thread_registry_add(thread);
        if (mini_os_add_thread_to_ready_running_list(thread) != MINI_OS_OK)
        {
            mini_os_thread_registry_remove(thread);
            mini_os_dl_bandwidth_release(runtime, period);
            mini_os_irq_restore(irq);
            mini_os_dl_activation_free(thread);
            mini_os_free(stack);
            mini_os_free(thread);
            return MINI_OS_NULL;
        }
        mini_os_irq_restore(irq);
    }
    mini_os_thread_reschedule_if_preempted();
    return thread;
}

mini_os_thread_t* mini_os_deadline_thread_create_static(const char* name, mini_os_uint32_t stack_size, mini_os_tick_t deadline, mini_os_tick_t period, mini_os_tick_t runtime, void (*entry)(void*), void* const parameter,
                                                        mini_os_uint32_t* stack_buffer, mini_os_thread_t* task_buffer)
{
    if (stack_size == 0 || !entry || !stack_buffer || !task_buffer)
        return MINI_OS_NULL;
    if (mini_os_dl_params_valid(runtime, deadline, period) == MINI_OS_FALSE)
        return MINI_OS_NULL; /* Linux constraint: 0 < runtime <= deadline <= period */
    stack_size &= ~(mini_os_uint32_t)(MINI_OS_STACK_ALIGN_SIZE - 1u); /* never pad past caller storage */
    if (mini_os_thread_init(task_buffer, name, stack_size, MINI_OS_DL_THREAD_PRIORITY, entry, parameter, stack_buffer) != MINI_OS_OK)
        return MINI_OS_NULL;
    /* per-task activation semaphore (heap owned even for a static thread) */
    task_buffer->dl_activation = mini_os_semaphore_create(MINI_OS_NULL, 1u, 0u);
    if (task_buffer->dl_activation == MINI_OS_NULL)
        return MINI_OS_NULL;
    if (mini_os_deadline_thread_init(task_buffer, runtime, deadline, period) != MINI_OS_OK)
    {
        mini_os_dl_activation_free(task_buffer);
        return MINI_OS_NULL;
    }
    {
        mini_os_irq_t irq = mini_os_irq_save();

        if (mini_os_dl_bandwidth_reserve(runtime, period) != MINI_OS_OK)
        {
            mini_os_irq_restore(irq);
            mini_os_dl_activation_free(task_buffer);
            return MINI_OS_NULL;
        }
        mini_os_thread_registry_add(task_buffer);
        if (mini_os_add_thread_to_ready_running_list(task_buffer) != MINI_OS_OK)
        {
            mini_os_thread_registry_remove(task_buffer);
            mini_os_dl_bandwidth_release(runtime, period);
            mini_os_irq_restore(irq);
            mini_os_dl_activation_free(task_buffer);
            return MINI_OS_NULL;
        }
        mini_os_irq_restore(irq);
    }
    mini_os_thread_reschedule_if_preempted();
    return task_buffer;
}
#endif /* MINI_OS_THREAD_DEADLINE */

#if MINI_OS_THREAD_EDF
/**
 * @brief Attach or clear a deadline on an ordinary thread (same-priority EDF)
 * @param[in] thread thread to configure; must not be a MINI_OS_SCHED_DEADLINE thread
 * @param[in] deadline relative deadline in ticks from now; 0 clears the deadline
 * @return MINI_OS_OK on success; MINI_OS_ERR_INVAL on a NULL argument or a
 *         MINI_OS_SCHED_DEADLINE thread
 * @details same-priority EDF: the thread keeps its priority and stays in the
 *          priority ready list, but inside that level it is ordered by earliest
 *          absolute deadline instead of FIFO and queued ahead of the ordinary
 *          threads. Clearing it (deadline == 0) restores FIFO/round-robin.
 * @note a READY/RUNNING thread is re-linked so the new order takes effect at
 *       once; a BLOCKED thread only changes its fields and is inserted in the
 *       right place when it wakes. No CBS: this is ordering, not a reservation.
 */
mini_os_err_t mini_os_thread_set_deadline(mini_os_thread_t* thread, mini_os_tick_t deadline)
{
    mini_os_thread_state_t state;
    mini_os_irq_t          irq;
    mini_os_bool_t         relink;
    mini_os_tick_t         now = 0;

    if (thread == MINI_OS_NULL
#if MINI_OS_THREAD_DEADLINE
        || thread->sched_policy == MINI_OS_SCHED_DEADLINE
#endif
    )
        return MINI_OS_ERR_INVAL; /* NULL, or a DL thread configured at creation */

    irq = mini_os_irq_save();
    state = thread->state;
    relink = (state == MINI_OS_THREAD_STATE_READY || state == MINI_OS_THREAD_STATE_RUNNING) ? MINI_OS_TRUE : MINI_OS_FALSE;

    if (relink == MINI_OS_TRUE)
        (void)mini_os_remove_thread_from_ready_running_list(thread);

    if (deadline == 0)
    {
        /* clear: back to ordinary FIFO / round-robin inside the level */
        thread->sched_policy = MINI_OS_SCHED_NORMAL;
        thread->dl_deadline_time = 0;
    }
    else
    {
        (void)mini_os_get_tick(&now);
        thread->sched_policy = MINI_OS_SCHED_EDF;
        thread->dl_deadline_time = now + deadline; /* relative deadline -> absolute */
    }

    if (relink == MINI_OS_TRUE)
    {
        /* remove() leaves the state alone and add() refuses READY/RUNNING, so
         * mark it off-list for the re-link; interrupts are masked here */
        thread->state = MINI_OS_THREAD_STATE_SUSPENDED;
        (void)mini_os_add_thread_to_ready_running_list(thread);
        if (state == MINI_OS_THREAD_STATE_RUNNING)
            thread->state = MINI_OS_THREAD_STATE_RUNNING; /* add() demoted it to READY */
    }
    mini_os_irq_restore(irq);

    /* the own deadline changed: a thread parked on a mutex pushes the new
     * requirement on to that mutex's owner, and a holder re-derives the earliest
     * deadline its waiters require (mirrors mini_os_thread_set_priority) */
    (void)mini_os_mutex_priority_recompute(thread);
    mini_os_thread_reschedule_if_preempted();
    return MINI_OS_OK;
}
#endif /* MINI_OS_THREAD_EDF */

#if MINI_OS_THREAD_DEADLINE
/**
 * @brief Read how many deadlines a DL thread has missed
 * @param[in] thread thread to query
 * @param[out] count receives the number of missed deadlines
 * @return MINI_OS_OK on success; MINI_OS_ERR_INVAL on a NULL argument
 * @note only MINI_OS_SCHED_DEADLINE threads can miss a deadline; every other
 *       policy keeps the counter at 0
 */
mini_os_err_t mini_os_thread_get_dl_miss_count(mini_os_thread_t* thread, mini_os_uint32_t* count)
{
    if (thread == MINI_OS_NULL || count == MINI_OS_NULL)
        return MINI_OS_ERR_INVAL;
    *count = thread->dl_miss_count;
    return MINI_OS_OK;
}

/**
 * @brief Read how many jobs a DL thread has finished
 * @param[in] thread thread to query
 * @param[out] count receives the number of finished jobs
 * @return MINI_OS_OK on success; MINI_OS_ERR_INVAL on a NULL argument
 * @note the counter is incremented by mini_os_deadline_job_finish(); every other
 *       policy keeps it at 0
 */
mini_os_err_t mini_os_thread_get_dl_finish_count(mini_os_thread_t* thread, mini_os_uint32_t* count)
{
    if (thread == MINI_OS_NULL || count == MINI_OS_NULL)
        return MINI_OS_ERR_INVAL;
    *count = thread->dl_finish_count;
    return MINI_OS_OK;
}

/**
 * @brief Read how many times a DL thread exhausted its budget (was throttled)
 * @param[in] thread thread to query
 * @param[out] count receives the throttle count
 * @return MINI_OS_OK on success; MINI_OS_ERR_INVAL on a NULL argument
 */
mini_os_err_t mini_os_thread_get_dl_throttle_count(mini_os_thread_t* thread, mini_os_uint32_t* count)
{
    if (thread == MINI_OS_NULL || count == MINI_OS_NULL)
        return MINI_OS_ERR_INVAL;
    *count = thread->dl_throttle_count;
    return MINI_OS_OK;
}

/**
 * @brief Renegotiate the budget and period of a DL thread (bandwidth change)
 * @note the new values take effect at the next job; dl_deadline_time is untouched.
 *       Pass 0 for a field to keep its current value (one field can change alone)
 */
mini_os_err_t mini_os_deadline_thread_set_bandwidth(mini_os_thread_t* thread, mini_os_tick_t runtime, mini_os_tick_t period)
{
    mini_os_irq_t irq;

    if (thread == MINI_OS_NULL || thread->sched_policy != MINI_OS_SCHED_DEADLINE)
        return MINI_OS_ERR_INVAL;
    if (runtime < 0 || period < 0)
        return MINI_OS_ERR_INVAL;

    /* 0 = keep the current value, so one field can be changed on its own:
     * set_bandwidth(t, 4, 0) changes only the runtime, (t, 0, 20) only the period */
    if (runtime == 0)
        runtime = thread->dl_run_time;
    if (period == 0)
        period = thread->dl_period;
    if (runtime <= 0 || period <= 0 || runtime > period)
        return MINI_OS_ERR_INVAL;
    if (runtime == thread->dl_run_time && period == thread->dl_period)
        return MINI_OS_OK; /* nothing to renegotiate */

    irq = mini_os_irq_save();
    if (thread->state != MINI_OS_THREAD_STATE_BLOCKED && thread->state != MINI_OS_THREAD_STATE_SUSPENDED)
    {
        mini_os_irq_restore(irq);
        return MINI_OS_ERR_BUSY; /* only while not contending: no re-link/re-park here */
    }

    /* admission renegotiation: give the old ticket back, then try to take the new one */
    mini_os_dl_bandwidth_release(thread->dl_run_time, thread->dl_period);
    if (mini_os_dl_bandwidth_reserve(runtime, period) != MINI_OS_OK)
    {
        (void)mini_os_dl_bandwidth_reserve(thread->dl_run_time, thread->dl_period); /* restore the old ticket */
        mini_os_irq_restore(irq);
        return MINI_OS_ERR_BUSY;
    }

    thread->dl_run_time = runtime;
    thread->dl_period = period;
    /* dl_deadline_time is deliberately left alone: the upcoming deadline does not
     * move, the new period applies from the following job boundary on */
    mini_os_irq_restore(irq);
    return MINI_OS_OK;
}
#endif /* MINI_OS_THREAD_DEADLINE */
#if MINI_OS_FIND_BY_NAME
/**
 * @brief Find a live thread by name
 * @param[in] name name to look for
 * @return thread handle on success; MINI_OS_NULL when name is MINI_OS_NULL or
 *         no live thread carries that name
 * @note walks the registry under the IRQ lock and skips TERMINATED/INVALID
 *       corpses awaiting reclamation by the idle thread
 */
mini_os_thread_t* mini_os_thread_find_by_name(const char* name)
{
    mini_os_thread_t* found = MINI_OS_NULL;
    mini_os_irq_t     irq;

    if (!name)
        return MINI_OS_NULL;
    irq = mini_os_irq_save();
    if (g_threads_list.next != MINI_OS_NULL)
    {
        for (mini_os_list_t* node = g_threads_list.next; node != &g_threads_list; node = node->next)
        {
            mini_os_thread_t* thread = mini_os_container_of(node, mini_os_thread_t, g_list_node);
            if (thread->state != MINI_OS_THREAD_STATE_TERMINATED && thread->state != MINI_OS_THREAD_STATE_INVALID && MINI_OS_STRCMP(thread->thread_name, name) == 0)
            {
                found = thread;
                break;
            }
        }
    }
    mini_os_irq_restore(irq);
    return found;
}
#endif
#if MINI_OS_TIME_SLICE
/**
 * @brief Set the time slice of a thread (ticks per round-robin quantum)
 * @param[in] thread thread to configure
 * @param[in] tick slice length in ticks; 0 = no slice limit
 * @return MINI_OS_OK on success; MINI_OS_ERR_INVAL when thread is MINI_OS_NULL
 * @note only has an effect when MINI_OS_TIME_SLICE is enabled
 */
mini_os_err_t mini_os_thread_set_timeslice(mini_os_thread_t* thread, mini_os_tick_t tick)
{
    mini_os_irq_t irq;

    if (thread == MINI_OS_NULL || tick < 0)
        return MINI_OS_ERR_INVAL;
    irq = mini_os_irq_save();
    thread->init_tick_num = tick;
    thread->remain_tick = tick;
    mini_os_irq_restore(irq);
    return MINI_OS_OK;
}

/**
 * @brief Get the configured time slice of a thread
 * @param[in] thread thread to query
 * @param[out] tick receives the configured slice length in ticks
 * @return MINI_OS_OK on success; MINI_OS_ERR_INVAL when thread/tick is MINI_OS_NULL
 */
mini_os_err_t mini_os_thread_get_timeslice(mini_os_thread_t* thread, mini_os_tick_t* tick)
{
    if (thread == MINI_OS_NULL || tick == MINI_OS_NULL)
        return MINI_OS_ERR_INVAL;
    *tick = thread->init_tick_num;
    return MINI_OS_OK;
}
#endif

/**
 * @brief Default idle hook body: reap corpses, check the stack, run the hook, sleep
 * @param[in] hook user hook run once per idle pass (MINI_OS_NULL = none)
 * @param[in] param argument passed to the hook
 * @return never returns
 * @note weak default: override it to change the idle behaviour
 */
MINI_OS_WEAK mini_os_err_t mini_os_thread_idle_hook(idle_hook_t hook, void* param)
{
    while (1)
    {
        mini_os_thread_defunct_execute(); /* reclaim terminated threads */
#if MINI_OS_STACK_OVERFLOW_CHECK
        mini_os_stack_overflow_check(); /* halt when the system stack ran over */
#endif
        if (hook != MINI_OS_NULL)
            hook(param);
        mini_os_wfi();
    }
    return MINI_OS_OK;
}

/**
 * @brief Default idle thread body (runs the idle hook loop)
 * @param[in] param argument forwarded to the idle hook
 */
MINI_OS_WEAK void mini_os_thread_idle_entry(void* param) { mini_os_thread_idle_hook(MINI_OS_NULL, param); }

/**
 * @brief Create the idle thread at the lowest priority
 * @note weak default: override it to customize the idle thread. The idle thread
 *       must never block, so it is created at MINI_OS_PRIORITY - 1
 */
MINI_OS_WEAK void mini_os_thread_idle_create(void) { s_idle_thread = mini_os_thread_create(MINI_OS_IDLE_THREAD_NAME, MINI_OS_DEFAULT_IDLE_STACK_SIZE, MINI_OS_PRIORITY - 1, mini_os_thread_idle_entry, MINI_OS_NULL); }
