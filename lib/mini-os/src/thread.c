/**
 * @file thread.c
 * @author H-000-H
 * @brief Thread lifecycle, priority/deadline inheritance hooks, and idle reclamation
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
static mini_os_list_t g_threads_list;

/* Init sentinel before main() so threads created pre-scheduler can register. */
MINI_OS_CONSTRUCTOR(MINI_OS_FIND_BY_NAME_CONSTRUCTOR) void mini_os_global_list_init(void) { mini_os_list_init(&g_threads_list); }
#endif

/* Link thread into the global name registry under IRQ lock (only on final publish). */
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

/* Unlink thread from the global name registry under IRQ lock (idempotent). */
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

/* Pend PendSV if outranked; trailing barrier makes the switch synchronous when unmasked. */
static void mini_os_thread_reschedule_if_preempted(void)
{
    (void)mini_os_schedule_yield_isr();
    mini_os_barrier();
}

/* Atomically register and ready a thread; rolls back registry on failure. */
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

/* Build initial Cortex-M exception + callee-saved frame growing down from stack top. */
static void* mini_os_thread_stack_init(mini_os_uint8_t* stack_buf, mini_os_uint32_t stack_size, void* param)
{
    volatile mini_os_uint32_t* sp = (volatile mini_os_uint32_t*)(stack_buf + stack_size);
    *(--sp) = 0x01000000u;                                                          /* xPSR (Thumb bit) */
    *(--sp) = (mini_os_uint32_t)(mini_os_size_t)mini_os_thread_entry_wrapper & ~1u; /* PC: halfword-aligned */
    *(--sp) = 0xFFFFFFFFu;                                                         /* LR */
    *(--sp) = 0u;
    *(--sp) = 0u;
    *(--sp) = 0u;
    *(--sp) = 0u;
    *(--sp) = (mini_os_uint32_t)(mini_os_size_t)param;                             /* R0: entry param */

    *(--sp) = 0u;                                                                  /* R11..R4 */
    *(--sp) = 0u;
    *(--sp) = 0u;
    *(--sp) = 0u;
    *(--sp) = 0u;
    *(--sp) = 0u;
    *(--sp) = 0u;
    *(--sp) = 0u;
#if MINI_OS_ARCH_HAS_FPU && MINI_OS_USE_FPU
    *(--sp) = 0u;                                                                  /* 0 = s16-s31 not stacked */
#endif
    return (void*)sp;
}

/* Initialize TCB invariants: self-linked list nodes, initial stack frame, detached NORMAL defaults. */
static mini_os_err_t mini_os_thread_init(mini_os_thread_t* thread, const char* name, mini_os_size_t stack_size, mini_os_uint8_t priority, void (*entry)(void*), void* param, mini_os_uint32_t* stack_buffer)
{
    if (entry == MINI_OS_NULL || priority >= MINI_OS_PRIORITY || stack_size < MINI_OS_THREAD_MIN_STACK_SIZE || (stack_size & 7u) != 0u || stack_buffer == MINI_OS_NULL || ((mini_os_size_t)stack_buffer & 7u) != 0u || thread == MINI_OS_NULL)
        return MINI_OS_ERR_INVAL;

    mini_os_set_name(thread->thread_name, name, MINI_OS_THREADS_NAME_LEN);

    thread->entry = entry;
    thread->param = param;
    thread->stack_size = stack_size;
    thread->stack_addr = stack_buffer;
    thread->priority = priority;
    thread->base_priority = priority;
#if MINI_OS_FIND_BY_NAME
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
    thread->is_detach = MINI_OS_TRUE;
    thread->is_joining = MINI_OS_FALSE;
    thread->is_terminated = MINI_OS_FALSE;
    thread->exit_retval = MINI_OS_NULL;
    thread->join_wait_sem = MINI_OS_NULL;
#endif

#if MINI_OS_THREAD_EDF || MINI_OS_THREAD_DEADLINE
    /* Must be initialized before publish; scheduler reads sched_policy on every switch. */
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
/* Return CBS admission reservation and unlink from s_dl_all_list on teardown. */
static void mini_os_dl_thread_release(mini_os_thread_t* thread)
{
    if (thread == MINI_OS_NULL || thread->sched_policy != MINI_OS_SCHED_DEADLINE)
        return;
    mini_os_dl_bandwidth_release(thread->dl_run_time, (mini_os_tick_t)thread->dl_period);
    mini_os_dl_all_list_remove(thread);
}

/* Delete heap-owned DL activation semaphore if present. */
static void mini_os_dl_activation_free(mini_os_thread_t* thread)
{
    if (thread != MINI_OS_NULL && thread->dl_activation != MINI_OS_NULL)
    {
        (void)mini_os_semaphore_delete(thread->dl_activation);
        thread->dl_activation = MINI_OS_NULL;
    }
}

/* Enforce Linux SCHED_DEADLINE invariant: 0 < runtime <= deadline <= period. */
static mini_os_bool_t mini_os_dl_params_valid(mini_os_tick_t runtime, mini_os_tick_t deadline, mini_os_tick_t period) { return (mini_os_bool_t)(runtime > 0 && deadline > 0 && period > 0 && runtime <= deadline && deadline <= period); }

/* DL selection ignores priority (global EDF), but mutex PI uses waiter->priority
 * to boost blockers; set to 0 (highest) because DL outranks every priority level. */
#define MINI_OS_DL_THREAD_PRIORITY ((mini_os_uint8_t)0)

/* Populate CBS fields for the initial period (full budget, absolute deadline = now + dl_deadline). */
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
    thread->dl_deadline_time = now + dl_deadline;
    thread->dl_deadline_inherit = 0;
    thread->dl_period = dl_period;
    thread->dl_throttled = MINI_OS_FALSE;
    thread->dl_job_done = MINI_OS_FALSE;
    thread->dl_miss_count = 0u;
    thread->dl_finish_count = 0u;
    thread->dl_throttle_count = 0u;
    return MINI_OS_OK;
}
#endif /* MINI_OS_THREAD_DEADLINE */

/* Running thread TCB; read directly by port context-switch assembly. */
mini_os_thread_t* mini_os_current_thread = MINI_OS_NULL;

mini_os_thread_t* mini_os_thread_get_current(void) { return mini_os_current_thread; }

static mini_os_thread_t* s_idle_thread = MINI_OS_NULL;

mini_os_thread_t* mini_os_thread_get_idle_handle(void) { return s_idle_thread; }

/* Terminated TCBs awaiting reclamation by mini_os_thread_defunct_execute(). */
static mini_os_list_t s_defunct_list;

/* Enqueue exited TCB for idle reclamation (lazy-inits sentinel). Caller holds IRQ lock. */
static void mini_os_defunct_list_insert(mini_os_thread_t* thread)
{
    if (s_defunct_list.next == MINI_OS_NULL)
        mini_os_list_init(&s_defunct_list);
    mini_os_list_tail(&thread->list_node, &s_defunct_list);
}

/* Initial PC target so returning from entry() exits cleanly instead of faulting. */
static void mini_os_thread_entry_wrapper(void* param)
{
    mini_os_current_thread->entry(param);
    mini_os_thread_exit(MINI_OS_NULL);
}

/* Reclaim unpinned corpses from idle: unlink and mark INVALID under IRQ lock,
 * then free outside the critical section to bound interrupt latency. */
static void mini_os_thread_defunct_execute(void)
{
    for (;;)
    {
        mini_os_thread_t*    dead = MINI_OS_NULL;
        mini_os_semaphore_t* join_sem = MINI_OS_NULL;
        mini_os_list_t*      node;
        mini_os_irq_t        irq = mini_os_irq_save();

        if (s_defunct_list.next != MINI_OS_NULL)
        {
            for (node = s_defunct_list.next; node != &s_defunct_list; node = node->next)
            {
                mini_os_thread_t* corpse = mini_os_container_of(node, mini_os_thread_t, list_node);
#if MINI_OS_THREAD_DETACH
                if (corpse->is_detach == MINI_OS_FALSE)
                    continue; /* pinned for join */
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
            dead->state = MINI_OS_THREAD_STATE_INVALID;
        }
        mini_os_irq_restore(irq);

        if (dead == MINI_OS_NULL)
            return;
        if (join_sem != MINI_OS_NULL)
            (void)mini_os_semaphore_delete(join_sem);
        /* mini_os_free() ignores non-heap pointers, leaving static buffers intact. */
        mini_os_free(dead->stack_addr);
        mini_os_free(dead);
    }
}

MINI_OS_NO_RETURN void mini_os_thread_exit(void* retval)
{
    mini_os_thread_t* thread = mini_os_current_thread;
    void (*cleanup)(void*);
    mini_os_irq_t irq;

    if (thread == MINI_OS_NULL)
        while (1);

    cleanup = thread->thread_cleanup;
    thread->thread_cleanup = MINI_OS_NULL;
    if (cleanup != MINI_OS_NULL)
        cleanup(thread->thread_cleanup_arg);

#if MINI_OS_THREAD_DEADLINE
    mini_os_dl_activation_free(thread);
#endif

    irq = mini_os_irq_save();

    (void)mini_os_mutex_kill_held(thread);
    mini_os_remove_thread_from_ready_running_list(thread);
#if MINI_OS_THREAD_DEADLINE
    mini_os_dl_thread_release(thread);
#endif

    thread->state = MINI_OS_THREAD_STATE_TERMINATED;
#if MINI_OS_THREAD_DETACH
    thread->is_terminated = MINI_OS_TRUE;
    thread->exit_retval = retval;
    if (thread->join_wait_sem != MINI_OS_NULL)
    {
        (void)mini_os_semaphore_give(thread->join_wait_sem);
    }
#else
    (void)retval;
#endif

    mini_os_defunct_list_insert(thread);

    /* Pend switch while masked so the published corpse never resumes before PendSV fires. */
    (void)mini_os_schedule_yield();
    mini_os_irq_restore(irq);
    while (1)
    {
    }
}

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

            /* Cancel sync wait outright so resume returns MINI_OS_ERR_TIMEOUT, and drop PI boost. */
            thread->resume_time = 0;
            if (waited != MINI_OS_NULL && thread->wait_list != &waited->semaphore.wait_list)
                waited = MINI_OS_NULL;
            mini_os_list_remove(&thread->wait_node);
            thread->wait_list = MINI_OS_NULL;
            thread->wait_mutex = MINI_OS_NULL;
            thread->wait_status = MINI_OS_FALSE;
            if (waited != MINI_OS_NULL && waited->owner != MINI_OS_NULL)
            {
                (void)mini_os_mutex_priority_recompute(waited->owner);
                recomputed = MINI_OS_TRUE;
            }
        }
        else
        {
            /* Freeze remaining plain-delay / CBS-throttle countdown. */
            thread->resume_time = (mini_os_tick_t)mini_os_wheel_remain(thread);
        }
        if (!mini_os_list_is_empty(&thread->list_node))
            mini_os_list_remove(&thread->list_node);
        thread->wheel_slot = (mini_os_uint8_t)MINI_OS_TICK_WHEEL;
        thread->round = 0;
    }
    else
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
        mini_os_wheel_insert(thread, (mini_os_uint32_t)thread->resume_time);
        thread->resume_time = 0;
    }
    else
    {
        if (mini_os_add_thread_to_ready_running_list(thread) == MINI_OS_OK)
            readied = MINI_OS_TRUE;
    }
    mini_os_irq_restore(irq);
    if (readied != MINI_OS_FALSE)
        mini_os_thread_reschedule_if_preempted();
    return MINI_OS_OK;
}

mini_os_thread_t* mini_os_thread_create(const char* name, mini_os_uint32_t stack_size, mini_os_uint8_t priority, void (*entry)(void*), void* param)
{
    mini_os_thread_t* thread;
    mini_os_uint32_t* stack;
    mini_os_uint32_t  aligned;

    if (stack_size == 0 || priority >= MINI_OS_PRIORITY || !entry)
        return MINI_OS_NULL;
    aligned = (mini_os_uint32_t)MINI_OS_STACK_ALIGN_UP(stack_size);
    if (aligned < stack_size)
        return MINI_OS_NULL;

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
    if (mini_os_thread_start(thread) != MINI_OS_OK)
    {
        mini_os_free(stack);
        mini_os_free(thread);
        return MINI_OS_NULL;
    }
    return thread;
}

/* Detach a BLOCKED thread from its sync wait list (recomputing mutex PI) and time wheel. Caller holds IRQ lock. */
static void mini_os_thread_unlink_blocked(mini_os_thread_t* thread)
{
    if (thread->wait_list != MINI_OS_NULL)
    {
        mini_os_mutex_t* waited = thread->wait_mutex;

        if (waited != MINI_OS_NULL && thread->wait_list != &waited->semaphore.wait_list)
            waited = MINI_OS_NULL;
        mini_os_list_remove(&thread->wait_node);
        thread->wait_list = MINI_OS_NULL;
        thread->wait_mutex = MINI_OS_NULL;
        if (waited != MINI_OS_NULL && waited->owner != MINI_OS_NULL)
        {
            (void)mini_os_mutex_priority_recompute(waited->owner);
        }
    }
    if (thread->wheel_slot < MINI_OS_TICK_WHEEL)
        (void)mini_os_wheel_remove(thread);
}

/* Validate delete target and extract join_wait_sem for post-unlock deletion. Caller holds IRQ lock. */
static mini_os_err_t mini_os_thread_delete_gate(mini_os_thread_t* thread, mini_os_semaphore_t** join_sem)
{
    *join_sem = MINI_OS_NULL;
    if (thread == mini_os_current_thread || thread->state == MINI_OS_THREAD_STATE_INVALID)
        return MINI_OS_ERR_INVAL;
#if MINI_OS_THREAD_DETACH
    if (thread->is_detach == MINI_OS_FALSE)
        return MINI_OS_ERR_BUSY;
    *join_sem = thread->join_wait_sem;
    thread->join_wait_sem = MINI_OS_NULL;
#endif
    return MINI_OS_OK;
}

/* Unlink live thread from scheduler/waits, drop in-flight object refs, and force-release held mutexes. Caller holds IRQ lock. */
static mini_os_bool_t mini_os_thread_teardown_live(mini_os_thread_t* thread)
{
    if (thread->state == MINI_OS_THREAD_STATE_READY || thread->state == MINI_OS_THREAD_STATE_RUNNING)
        mini_os_remove_thread_from_ready_running_list(thread);
    else if (thread->state == MINI_OS_THREAD_STATE_BLOCKED)
        mini_os_thread_unlink_blocked(thread);
    mini_os_sync_wait_ref_drop_all(thread);
    return mini_os_mutex_kill_held(thread);
}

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
        return MINI_OS_ERR_INVAL; /* TERMINATED heap threads belong to the idle reaper */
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
    mini_os_dl_thread_release(thread);
#endif
    mini_os_thread_registry_remove(thread);
    thread->state = MINI_OS_THREAD_STATE_INVALID;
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

mini_os_thread_t* mini_os_thread_create_static(const char* name, mini_os_uint32_t stack_size, mini_os_uint8_t priority, void (*entry)(void*), void* param, mini_os_uint32_t* stack_buffer, mini_os_thread_t* task_buffer)
{
    if (stack_size == 0 || priority >= MINI_OS_PRIORITY || !entry || !stack_buffer || !task_buffer)
        return MINI_OS_NULL;
    /* Round down so caller-provided stack_buffer is never overrun. */
    stack_size &= ~(mini_os_uint32_t)(MINI_OS_STACK_ALIGN_SIZE - 1u);
    if (mini_os_thread_init(task_buffer, name, stack_size, priority, entry, param, stack_buffer) != MINI_OS_OK)
        return MINI_OS_NULL;
    if (mini_os_thread_start(task_buffer) != MINI_OS_OK)
        return MINI_OS_NULL;
    return task_buffer;
}

/* Handle all 3 static TCB states (live, TERMINATED in s_defunct_list, or INVALID already
 * unlinked by idle) under IRQ lock, then scrub caller storage unmasked for O(1) IRQ latency. */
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
        return MINI_OS_ERR_INVAL;
    }
#if MINI_OS_THREAD_DETACH
    if (thread->is_detach == MINI_OS_FALSE)
    {
        mini_os_irq_restore(irq);
        return MINI_OS_ERR_BUSY;
    }
    join_sem = thread->join_wait_sem;
    thread->join_wait_sem = MINI_OS_NULL;
#endif

    if (thread->state == MINI_OS_THREAD_STATE_TERMINATED)
    {
        mini_os_list_remove(&thread->list_node);
        mini_os_thread_registry_remove(thread);
    }
    else if (thread->state != MINI_OS_THREAD_STATE_INVALID)
    {
        woken = mini_os_thread_teardown_live(thread);
#if MINI_OS_THREAD_DEADLINE
        dl_sem = thread->dl_activation;
        thread->dl_activation = MINI_OS_NULL;
        mini_os_dl_thread_release(thread);
#endif
        mini_os_thread_registry_remove(thread);
    }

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
        return MINI_OS_ERR_BUSY;
    }
    thread->is_detach = MINI_OS_TRUE;
    mini_os_irq_restore(irq);
    return MINI_OS_OK;
}

/* Pin target (is_detach = FALSE, is_joining = TRUE) in the first critical section
 * before unmasking to allocate join_wait_sem so idle/delete/second joiners cannot race. */
mini_os_err_t mini_os_thread_join(mini_os_thread_t* thread, void** thread_return, mini_os_tick_t timeout_tick)
{
    mini_os_semaphore_t* fresh;
    mini_os_semaphore_t* wait_sem;
    mini_os_bool_t       owned_sem;
    mini_os_bool_t       was_detach;
    mini_os_bool_t       terminated;
    mini_os_err_t        ret;
    void*                retval;
    mini_os_irq_t        irq;

    if (thread == MINI_OS_NULL || thread == mini_os_current_thread || mini_os_current_thread == MINI_OS_NULL)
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
        return MINI_OS_ERR_BUSY;
    }
    terminated = thread->is_terminated;
    retval = thread->exit_retval;
    if (terminated || timeout_tick == 0)
    {
        if (terminated)
            thread->is_detach = MINI_OS_TRUE;
        mini_os_irq_restore(irq);
        if (!terminated)
            return MINI_OS_ERR_AGAIN;
        if (thread_return != MINI_OS_NULL)
            *thread_return = retval;
        return MINI_OS_OK;
    }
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
        ret = MINI_OS_OK; /* exited before join_wait_sem was installed */
    else
        ret = mini_os_semaphore_take(wait_sem, timeout_tick);

    irq = mini_os_irq_save();
    terminated = thread->is_terminated;
    retval = thread->exit_retval;
    thread->is_joining = MINI_OS_FALSE;
    if (ret == MINI_OS_OK || terminated)
    {
        thread->is_detach = MINI_OS_TRUE;
    }
    else
    {
        thread->is_detach = was_detach;
    }
    mini_os_irq_restore(irq);

    if (ret != MINI_OS_OK && !terminated)
        return ret;

#if MINI_OS_THREAD_DETACH
    /* Free semaphore created here eagerly instead of deferring to idle. */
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

mini_os_err_t mini_os_thread_yield(void) { return mini_os_schedule_yield(); }

mini_os_err_t mini_os_thread_delay_tick(mini_os_uint32_t ticks)
{
    if (ticks == 0)
        return MINI_OS_OK;
    mini_os_schedule_delay(ticks);
    return MINI_OS_OK;
}

mini_os_err_t mini_os_thread_delay_ms(mini_os_uint32_t ms)
{
    if (ms == 0)
        return MINI_OS_OK;
    mini_os_schedule_delay(MINI_OS_MS_TO_TICK(ms));
    return MINI_OS_OK;
}

mini_os_err_t mini_os_thread_delay_tick_until(mini_os_uint32_t ticks)
{
    mini_os_uint32_t remain;

    if (mini_os_thread_get_current() == MINI_OS_NULL)
        return MINI_OS_ERR_INVAL;

    remain = mini_os_tick_until(ticks);
    if (remain == 0u)
        return MINI_OS_OK;
    mini_os_schedule_delay(remain);
    return MINI_OS_OK;
}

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

/* Re-link runnable thread into new priority bucket; transiently set SUSPENDED while
 * masked because remove() preserves state and add() rejects READY/RUNNING.
 * Does not yield so mutex unlock can complete its semaphore handoff first. */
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
        (void)mini_os_remove_thread_from_ready_running_list(thread);
        thread->priority = priority;
        thread->state = MINI_OS_THREAD_STATE_SUSPENDED;
        (void)mini_os_add_thread_to_ready_running_list(thread);
        if (state == MINI_OS_THREAD_STATE_RUNNING)
            thread->state = MINI_OS_THREAD_STATE_RUNNING;
    }
    else
    {
        thread->priority = priority;
    }
    mini_os_irq_restore(irq);
    return MINI_OS_OK;
}

#if MINI_OS_THREAD_EDF || MINI_OS_THREAD_DEADLINE
/* Re-link runnable thread when effective deadline ordering or DL-class promotion changes
 * (transient SUSPENDED under IRQ lock, as in priority_apply). Does not yield. */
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
    /* Plain NORMAL threads with neither old nor new inherited deadline stay put to preserve FIFO order. */
    relink = (mini_os_bool_t)(thread->sched_policy != MINI_OS_SCHED_NORMAL || thread->dl_deadline_inherit != 0 || deadline != 0);
#else
    relink = (mini_os_bool_t)(thread->sched_policy == MINI_OS_SCHED_EDF);
#endif

    if (relink != MINI_OS_FALSE && (state == MINI_OS_THREAD_STATE_READY || state == MINI_OS_THREAD_STATE_RUNNING))
    {
        (void)mini_os_remove_thread_from_ready_running_list(thread);
        thread->dl_deadline_inherit = deadline;
        thread->state = MINI_OS_THREAD_STATE_SUSPENDED;
        (void)mini_os_add_thread_to_ready_running_list(thread);
        if (state == MINI_OS_THREAD_STATE_RUNNING)
            thread->state = MINI_OS_THREAD_STATE_RUNNING;
    }
    else
    {
        thread->dl_deadline_inherit = deadline;
    }
    mini_os_irq_restore(irq);
    return MINI_OS_OK;
}
#endif /* MINI_OS_THREAD_EDF || MINI_OS_THREAD_DEADLINE */

mini_os_err_t mini_os_thread_set_priority(mini_os_thread_t* thread, mini_os_uint8_t priority)
{
    mini_os_err_t err;
    mini_os_irq_t irq;

    if (!thread || priority >= MINI_OS_PRIORITY)
        return MINI_OS_ERR_INVAL;

    irq = mini_os_irq_save();
    thread->base_priority = priority;
    mini_os_irq_restore(irq);

    /* Re-derive effective priority across held mutexes and propagate through any waited mutex. */
    err = mini_os_mutex_priority_recompute(thread);
    if (err == MINI_OS_OK)
        mini_os_thread_reschedule_if_preempted();
    return err;
}

mini_os_err_t mini_os_thread_get_priority(mini_os_thread_t* thread, mini_os_uint8_t* priority)
{
    if (!thread || !priority)
        return MINI_OS_ERR_INVAL;
    *priority = thread->priority;
    return MINI_OS_OK;
}

mini_os_err_t mini_os_thread_get_state(mini_os_thread_t* thread, mini_os_thread_state_t* state)
{
    if (!thread || !state)
        return MINI_OS_ERR_INVAL;
    *state = thread->state;
    return MINI_OS_OK;
}

mini_os_err_t mini_os_thread_set_user_data(mini_os_thread_t* thread, mini_os_user_data_t user_data)
{
    if (!thread)
        return MINI_OS_ERR_INVAL;
    thread->user_data = user_data;
    return MINI_OS_OK;
}

mini_os_err_t mini_os_thread_get_user_data(mini_os_thread_t* thread, mini_os_user_data_t* user_data)
{
    if (!thread || !user_data)
        return MINI_OS_ERR_INVAL;
    *user_data = thread->user_data;
    return MINI_OS_OK;
}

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
        return MINI_OS_NULL;
    aligned = (mini_os_uint32_t)MINI_OS_STACK_ALIGN_UP(stack_size);
    if (aligned < stack_size)
        return MINI_OS_NULL;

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
    /* Reserve bandwidth and publish atomically under IRQ lock. */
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
        mini_os_dl_all_list_add(thread);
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
        return MINI_OS_NULL;
    stack_size &= ~(mini_os_uint32_t)(MINI_OS_STACK_ALIGN_SIZE - 1u);
    if (mini_os_thread_init(task_buffer, name, stack_size, MINI_OS_DL_THREAD_PRIORITY, entry, parameter, stack_buffer) != MINI_OS_OK)
        return MINI_OS_NULL;
    /* dl_activation is heap-allocated even for static DL threads. */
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
        mini_os_dl_all_list_add(task_buffer);
        mini_os_irq_restore(irq);
    }
    mini_os_thread_reschedule_if_preempted();
    return task_buffer;
}
#endif /* MINI_OS_THREAD_DEADLINE */

#if MINI_OS_THREAD_EDF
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
        return MINI_OS_ERR_INVAL;

    irq = mini_os_irq_save();
    state = thread->state;
    relink = (state == MINI_OS_THREAD_STATE_READY || state == MINI_OS_THREAD_STATE_RUNNING) ? MINI_OS_TRUE : MINI_OS_FALSE;

    if (relink == MINI_OS_TRUE)
        (void)mini_os_remove_thread_from_ready_running_list(thread);

    if (deadline == 0)
    {
        thread->sched_policy = MINI_OS_SCHED_NORMAL;
        thread->dl_deadline_time = 0;
    }
    else
    {
        (void)mini_os_get_tick(&now);
        thread->sched_policy = MINI_OS_SCHED_EDF;
        thread->dl_deadline_time = now + deadline;
    }

    if (relink == MINI_OS_TRUE)
    {
        thread->state = MINI_OS_THREAD_STATE_SUSPENDED;
        (void)mini_os_add_thread_to_ready_running_list(thread);
        if (state == MINI_OS_THREAD_STATE_RUNNING)
            thread->state = MINI_OS_THREAD_STATE_RUNNING;
    }
    mini_os_irq_restore(irq);

    /* Propagate updated own deadline across held/waited mutexes. */
    (void)mini_os_mutex_priority_recompute(thread);
    mini_os_thread_reschedule_if_preempted();
    return MINI_OS_OK;
}
#endif /* MINI_OS_THREAD_EDF */

#if MINI_OS_THREAD_DEADLINE
mini_os_err_t mini_os_thread_get_dl_miss_count(mini_os_thread_t* thread, mini_os_uint32_t* count)
{
    if (thread == MINI_OS_NULL || count == MINI_OS_NULL)
        return MINI_OS_ERR_INVAL;
    *count = thread->dl_miss_count;
    return MINI_OS_OK;
}

mini_os_err_t mini_os_thread_get_dl_finish_count(mini_os_thread_t* thread, mini_os_uint32_t* count)
{
    if (thread == MINI_OS_NULL || count == MINI_OS_NULL)
        return MINI_OS_ERR_INVAL;
    *count = thread->dl_finish_count;
    return MINI_OS_OK;
}

mini_os_err_t mini_os_thread_get_dl_throttle_count(mini_os_thread_t* thread, mini_os_uint32_t* count)
{
    if (thread == MINI_OS_NULL || count == MINI_OS_NULL)
        return MINI_OS_ERR_INVAL;
    *count = thread->dl_throttle_count;
    return MINI_OS_OK;
}

mini_os_err_t mini_os_deadline_thread_set_bandwidth(mini_os_thread_t* thread, mini_os_tick_t runtime, mini_os_tick_t period)
{
    mini_os_irq_t irq;

    if (thread == MINI_OS_NULL || thread->sched_policy != MINI_OS_SCHED_DEADLINE)
        return MINI_OS_ERR_INVAL;
    if (runtime < 0 || period < 0)
        return MINI_OS_ERR_INVAL;

    if (runtime == 0)
        runtime = thread->dl_run_time;
    if (period == 0)
        period = thread->dl_period;
    if (runtime <= 0 || period <= 0 || runtime > period)
        return MINI_OS_ERR_INVAL;
    if (runtime == thread->dl_run_time && period == thread->dl_period)
        return MINI_OS_OK;

    irq = mini_os_irq_save();
    if (thread->state != MINI_OS_THREAD_STATE_BLOCKED && thread->state != MINI_OS_THREAD_STATE_SUSPENDED)
    {
        mini_os_irq_restore(irq);
        return MINI_OS_ERR_BUSY;
    }

    /* Swap admission reservation atomically, rolling back to old ticket if cap is exceeded. */
    mini_os_dl_bandwidth_release(thread->dl_run_time, thread->dl_period);
    if (mini_os_dl_bandwidth_reserve(runtime, period) != MINI_OS_OK)
    {
        (void)mini_os_dl_bandwidth_reserve(thread->dl_run_time, thread->dl_period);
        mini_os_irq_restore(irq);
        return MINI_OS_ERR_BUSY;
    }

    thread->dl_run_time = runtime;
    thread->dl_period = period;
    mini_os_irq_restore(irq);
    return MINI_OS_OK;
}
#endif /* MINI_OS_THREAD_DEADLINE */
#if MINI_OS_FIND_BY_NAME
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

mini_os_err_t mini_os_thread_get_timeslice(mini_os_thread_t* thread, mini_os_tick_t* tick)
{
    if (thread == MINI_OS_NULL || tick == MINI_OS_NULL)
        return MINI_OS_ERR_INVAL;
    *tick = thread->init_tick_num;
    return MINI_OS_OK;
}
#endif

MINI_OS_WEAK mini_os_err_t mini_os_thread_idle_hook(idle_hook_t hook, void* param)
{
    while (1)
    {
        mini_os_thread_defunct_execute();
#if MINI_OS_STACK_OVERFLOW_CHECK
        mini_os_stack_overflow_check();
#endif
        if (hook != MINI_OS_NULL)
            hook(param);
        mini_os_wfi();
    }
    return MINI_OS_OK;
}

MINI_OS_WEAK void mini_os_thread_idle_entry(void* param) { mini_os_thread_idle_hook(MINI_OS_NULL, param); }

MINI_OS_WEAK void mini_os_thread_idle_create(void) { s_idle_thread = mini_os_thread_create(MINI_OS_IDLE_THREAD_NAME, MINI_OS_DEFAULT_IDLE_STACK_SIZE, MINI_OS_PRIORITY - 1, mini_os_thread_idle_entry, MINI_OS_NULL); }
