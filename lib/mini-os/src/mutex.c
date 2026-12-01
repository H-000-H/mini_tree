/**
 * @file mutex.c
 * @author H-000-H
 * @brief Mutex implementation with transitive priority and deadline inheritance
 * @copyright SPDX-License-Identifier: Apache-2.0
 */
#include <mutex.h>

#include "minierr.h"
#include <list.h>
#include <memory.h>
#include <mini_config.h>
#include <obj.h>
#include <redef.h>
#include <schedule.h>
#include <semaphore.h>
#include <thread.h>

/* Effective deadline folded into inheritance before parking (0 if disabled/none). */
#if MINI_OS_THREAD_EDF || MINI_OS_THREAD_DEADLINE
#define MINI_OS_MUTEX_DEADLINE_OF(thread) mini_os_thread_effective_deadline(thread)
#else
#define MINI_OS_MUTEX_DEADLINE_OF(thread) ((mini_os_tick_t)0)
#endif

#if MINI_OS_FIND_BY_NAME
static mini_os_list_t g_mutex_list;

/* Initialize global registry before main so static constructors can register mutexes. */
MINI_OS_CONSTRUCTOR(MINI_OS_MUTEX_REGISTRY_CONSTRUCTOR) void mini_os_mutex_registry_init(void) { mini_os_list_init(&g_mutex_list); }
#endif

/* Highest priority (lowest numeric value) on mutex wait list, or MINI_OS_PRIORITY if empty.
 * Caller holds IRQ lock. */
static mini_os_uint8_t mini_os_mutex_highest_waiter(mini_os_mutex_t* mutex)
{
    mini_os_list_t* node;
    mini_os_uint8_t highest = MINI_OS_PRIORITY;

    for (node = mutex->semaphore.wait_list.next; node != &mutex->semaphore.wait_list; node = node->next)
    {
        mini_os_thread_t* waiter = mini_os_container_of(node, mini_os_thread_t, wait_node);

        if (waiter->priority < highest)
            highest = waiter->priority;
    }
    return highest;
}

/* Effective priority required by thread->base_priority and all held mutexes.
 * Caller holds IRQ lock. */
static mini_os_uint8_t mini_os_mutex_required_priority(mini_os_thread_t* thread)
{
    mini_os_list_t* node;
    mini_os_uint8_t required = thread->base_priority;

    for (node = thread->hold_list.next; node != &thread->hold_list; node = node->next)
    {
        mini_os_mutex_t* held = mini_os_container_of(node, mini_os_mutex_t, hold_node);
        mini_os_uint8_t  waiter = mini_os_mutex_highest_waiter(held);

        if (waiter < required)
            required = waiter;
    }
    return required;
}

#if MINI_OS_THREAD_EDF || MINI_OS_THREAD_DEADLINE
/* Earliest effective deadline among parked waiters of mutex, or 0 if none.
 * Caller holds IRQ lock. */
static mini_os_tick_t mini_os_mutex_earliest_waiter_deadline(mini_os_mutex_t* mutex)
{
    mini_os_list_t* node;
    mini_os_tick_t  earliest = 0;

    for (node = mutex->semaphore.wait_list.next; node != &mutex->semaphore.wait_list; node = node->next)
    {
        mini_os_thread_t* waiter = mini_os_container_of(node, mini_os_thread_t, wait_node);
        mini_os_tick_t    deadline = mini_os_thread_effective_deadline(waiter);

        if (deadline != 0 && (earliest == 0 || mini_os_deadline_before(deadline, earliest) != MINI_OS_FALSE))
            earliest = deadline;
    }
    return earliest;
}

/* Earliest waiter deadline across all mutexes in thread->hold_list (0 if none; own
 * dl_deadline_time is kept separate). Caller holds IRQ lock. */
static mini_os_tick_t mini_os_mutex_required_deadline(mini_os_thread_t* thread)
{
    mini_os_list_t* node;
    mini_os_tick_t  required = 0;

    for (node = thread->hold_list.next; node != &thread->hold_list; node = node->next)
    {
        mini_os_mutex_t* held = mini_os_container_of(node, mini_os_mutex_t, hold_node);
        mini_os_tick_t   waiter = mini_os_mutex_earliest_waiter_deadline(held);

        if (waiter != 0 && (required == 0 || mini_os_deadline_before(waiter, required) != MINI_OS_FALSE))
            required = waiter;
    }
    return required;
}
#endif /* MINI_OS_THREAD_EDF || MINI_OS_THREAD_DEADLINE */

/* Recompute priority/deadline of thread (folding in extra/extra_deadline for a taker
 * not yet on wait_list) and propagate up wait_mutex up to MINI_OS_MUTEX_PI_CHAIN_MAX.
 * Caller holds IRQ lock. */
static void mini_os_mutex_propagate(mini_os_thread_t* thread, mini_os_uint8_t extra, mini_os_tick_t extra_deadline, mini_os_uint32_t depth)
{
#if !(MINI_OS_THREAD_EDF || MINI_OS_THREAD_DEADLINE)
    (void)extra_deadline;
#endif
    while (thread != MINI_OS_NULL && depth < MINI_OS_MUTEX_PI_CHAIN_MAX)
    {
        mini_os_uint8_t  required = mini_os_mutex_required_priority(thread);
        mini_os_mutex_t* waited;

        if (extra < required)
            required = extra;
        if (required != thread->priority)
            (void)mini_os_thread_priority_apply(thread, required);

#if MINI_OS_THREAD_EDF || MINI_OS_THREAD_DEADLINE
        {
            mini_os_tick_t required_deadline = mini_os_mutex_required_deadline(thread);

            if (extra_deadline != 0 && (required_deadline == 0 || mini_os_deadline_before(extra_deadline, required_deadline) != MINI_OS_FALSE))
                required_deadline = extra_deadline;
            if (required_deadline != thread->dl_deadline_inherit)
                (void)mini_os_thread_deadline_apply(thread, required_deadline);
            extra_deadline = required_deadline;
        }
#endif

        waited = thread->wait_mutex;
        if (waited == MINI_OS_NULL || thread->wait_list != &waited->semaphore.wait_list)
            return;
        thread = waited->owner;
        extra = required;
        depth++;
    }
}

/* Abort all parked waiters on destroy/owner-death; clear wait_mutex first so their
 * wakeup path never dereferences a freed mutex. Caller holds IRQ lock. */
static mini_os_bool_t mini_os_mutex_kill_waiters(mini_os_mutex_t* mutex)
{
    mini_os_list_t* node;
    mini_os_list_t* next;
    mini_os_bool_t  woken = MINI_OS_FALSE;
    mini_os_bool_t  report_dead = (mini_os_obj_kill_error(&mutex->obj) == MINI_OS_ERR_DEAD) ? MINI_OS_TRUE : MINI_OS_FALSE;

    for (node = mutex->semaphore.wait_list.next; node != &mutex->semaphore.wait_list; node = next)
    {
        mini_os_thread_t* thread = mini_os_container_of(node, mini_os_thread_t, wait_node);

        next = node->next;
        thread->wait_mutex = MINI_OS_NULL;
        mini_os_sync_wake_thread(thread, report_dead);
        woken = MINI_OS_TRUE;
    }
    return woken;
}

/* Initialize mutex descriptor; embedded semaphore uses static-storage flags since only
 * the outer mutex reclaims descriptor memory. */
static mini_os_err_t mini_os_mutex_init(mini_os_mutex_t* mutex, const char* name, mini_os_bool_t is_recursive, mini_os_bool_t heap_owned)
{
    if (mutex == MINI_OS_NULL)
        return MINI_OS_ERR_INVAL;

    mini_os_set_name(mutex->semaphore.name, name, MINI_OS_SEMAPHORE_NAME_LEN);
    mutex->semaphore.count = 1u;
    mutex->semaphore.max_count = 1u;
    mini_os_obj_init(&mutex->semaphore.obj, MINI_OS_FALSE);
    mini_os_list_init(&mutex->semaphore.wait_list);
    mutex->owner = MINI_OS_NULL;
    mutex->depth = 0u;
    mutex->is_recursive = is_recursive;
    mini_os_list_init(&mutex->hold_node);
    mini_os_obj_init(&mutex->obj, heap_owned);

#if MINI_OS_FIND_BY_NAME
    {
        mini_os_irq_t irq = mini_os_irq_save();

        mini_os_list_init(&mutex->g_list_node);
        mini_os_list_tail(&mutex->g_list_node, &g_mutex_list);
        mini_os_irq_restore(irq);
    }
#endif
    return MINI_OS_OK;
}

mini_os_mutex_t* mini_os_mutex_create(const char* name)
{
    mini_os_mutex_t* mutex = (mini_os_mutex_t*)mini_os_malloc(sizeof(mini_os_mutex_t));

    if (mutex == MINI_OS_NULL)
        return MINI_OS_NULL;
    if (mini_os_mutex_init(mutex, name, MINI_OS_FALSE, MINI_OS_TRUE) != MINI_OS_OK)
    {
        (void)mini_os_free(mutex);
        return MINI_OS_NULL;
    }
    return mutex;
}

mini_os_mutex_t* mini_os_mutex_recursive_create(const char* name)
{
    mini_os_mutex_t* mutex = (mini_os_mutex_t*)mini_os_malloc(sizeof(mini_os_mutex_t));

    if (mutex == MINI_OS_NULL)
        return MINI_OS_NULL;
    if (mini_os_mutex_init(mutex, name, MINI_OS_TRUE, MINI_OS_TRUE) != MINI_OS_OK)
    {
        (void)mini_os_free(mutex);
        return MINI_OS_NULL;
    }
    return mutex;
}

mini_os_mutex_t* mini_os_mutex_create_static(mini_os_mutex_t* mutex, const char* name)
{
    if (mutex == MINI_OS_NULL)
        return MINI_OS_NULL;
    if (mini_os_mutex_init(mutex, name, MINI_OS_FALSE, MINI_OS_FALSE) != MINI_OS_OK)
        return MINI_OS_NULL;
    return mutex;
}

mini_os_mutex_t* mini_os_mutex_recursive_create_static(const char* name, mini_os_mutex_t* mutex)
{
    if (mutex == MINI_OS_NULL)
        return MINI_OS_NULL;
    if (mini_os_mutex_init(mutex, name, MINI_OS_TRUE, MINI_OS_FALSE) != MINI_OS_OK)
        return MINI_OS_NULL;
    return mutex;
}

mini_os_err_t mini_os_mutex_lock(mini_os_mutex_t* mutex, mini_os_tick_t timeout_tick)
{
    mini_os_thread_t* current;
    mini_os_mutex_t*  parked_on;
    mini_os_err_t     ret;
    mini_os_irq_t     irq;

    if (mutex == MINI_OS_NULL)
        return MINI_OS_ERR_INVAL;
    ret = mini_os_obj_acquire(&mutex->obj);
    if (ret != MINI_OS_OK)
        return ret;

    irq = mini_os_irq_save();
    current = mini_os_thread_get_current();
    if (current == MINI_OS_NULL)
    {
        mini_os_irq_restore(irq);
        ret = MINI_OS_ERR_INVAL;
    }
    else if (mutex->semaphore.count > 0u)
    {
        mutex->semaphore.count--;
        mutex->owner = current;
        mutex->depth = 1u;
        mini_os_list_tail(&mutex->hold_node, &current->hold_list);
        mini_os_irq_restore(irq);
        ret = MINI_OS_OK;
    }
    else if (mutex->owner == current)
    {
        if (mutex->is_recursive == MINI_OS_FALSE)
        {
            mini_os_irq_restore(irq);
            ret = MINI_OS_ERR_BUSY;
        }
        else if (mutex->depth == MINI_OS_UINT8_MAX)
        {
            mini_os_irq_restore(irq);
            ret = MINI_OS_ERR_BUSY;
        }
        else
        {
            mutex->depth++;
            mini_os_irq_restore(irq);
            ret = MINI_OS_OK;
        }
    }
    else if (timeout_tick == 0)
    {
        mini_os_irq_restore(irq);
        ret = MINI_OS_ERR_AGAIN;
    }
    else
    {
        if (mutex->owner != MINI_OS_NULL)
        {
            /* Pass our priority/deadline via extra since we are not on wait_list yet. */
            current->wait_mutex = mutex;
            mini_os_mutex_propagate(mutex->owner, current->priority, MINI_OS_MUTEX_DEADLINE_OF(current), 0u);
        }
        /* Track outer mutex ref on TCB so thread deletion while parked inside semaphore_take() drops it. */
        mini_os_sync_wait_ref_push(current, &mutex->obj, mutex, sizeof(mini_os_mutex_t));
        mini_os_irq_restore(irq);

        ret = mini_os_semaphore_take(&mutex->semaphore, timeout_tick);

        irq = mini_os_irq_save();
        mini_os_sync_wait_ref_pop(current);
        parked_on = current->wait_mutex;
        current->wait_mutex = MINI_OS_NULL;
        if (ret == MINI_OS_OK)
        {
            mutex->owner = current;
            mutex->depth = 1u;
            mini_os_list_tail(&mutex->hold_node, &current->hold_list);
            /* Inherit requirements from any waiters still queued behind us. */
            mini_os_mutex_propagate(current, MINI_OS_PRIORITY, 0, 0u);
        }
        else if (ret == MINI_OS_ERR_TIMEOUT && parked_on == mutex && mutex->owner != MINI_OS_NULL)
        {
            /* Drop our boost; parked_on is NULL if kill-delete already tore down the mutex. */
            mini_os_mutex_propagate(mutex->owner, MINI_OS_PRIORITY, 0, 0u);
        }
        mini_os_irq_restore(irq);
    }
    mini_os_obj_release(&mutex->obj, mutex, sizeof(mini_os_mutex_t));
    return ret;
}

mini_os_err_t mini_os_mutex_unlock(mini_os_mutex_t* mutex)
{
    mini_os_thread_t* current;
    mini_os_irq_t     irq;

    if (mutex == MINI_OS_NULL)
        return MINI_OS_ERR_INVAL;

    irq = mini_os_irq_save();
    current = mini_os_thread_get_current();
    if (current == MINI_OS_NULL || mutex->owner != current)
    {
        mini_os_irq_restore(irq);
        return MINI_OS_ERR_INVAL;
    }
    mutex->depth--;
    if (mutex->depth > 0u)
    {
        mini_os_irq_restore(irq);
        return MINI_OS_OK;
    }
    /* Drop this mutex's PI/DI boost under IRQ lock before semaphore_give() wakes a waiter and yields. */
    mini_os_list_remove(&mutex->hold_node);
    mutex->owner = MINI_OS_NULL;
    mini_os_mutex_propagate(current, MINI_OS_PRIORITY, 0, 0u);
    mini_os_irq_restore(irq);

    return mini_os_semaphore_give(&mutex->semaphore);
}

mini_os_err_t mini_os_mutex_lock_isr(mini_os_mutex_t* mutex)
{
    mini_os_thread_t* current;
    mini_os_irq_t     irq;

    if (mutex == MINI_OS_NULL)
        return MINI_OS_ERR_INVAL;

    irq = mini_os_irq_save();
    current = mini_os_thread_get_current();
    if (current == MINI_OS_NULL)
    {
        mini_os_irq_restore(irq);
        return MINI_OS_ERR_INVAL;
    }
    if (mutex->semaphore.count > 0u)
    {
        mutex->semaphore.count--;
        mutex->owner = current;
        mutex->depth = 1u;
        mini_os_list_tail(&mutex->hold_node, &current->hold_list);
        mini_os_irq_restore(irq);
        return MINI_OS_OK;
    }
    if (mutex->owner == current)
    {
        if (mutex->is_recursive == MINI_OS_FALSE || mutex->depth == MINI_OS_UINT8_MAX)
        {
            mini_os_irq_restore(irq);
            return MINI_OS_ERR_BUSY;
        }
        mutex->depth++;
        mini_os_irq_restore(irq);
        return MINI_OS_OK;
    }
    mini_os_irq_restore(irq);
    return MINI_OS_ERR_AGAIN;
}

mini_os_err_t mini_os_mutex_unlock_isr(mini_os_mutex_t* mutex)
{
    mini_os_thread_t* current;
    mini_os_irq_t     irq;

    if (mutex == MINI_OS_NULL)
        return MINI_OS_ERR_INVAL;

    irq = mini_os_irq_save();
    current = mini_os_thread_get_current();
    if (current == MINI_OS_NULL || mutex->owner != current)
    {
        mini_os_irq_restore(irq);
        return MINI_OS_ERR_INVAL;
    }
    mutex->depth--;
    if (mutex->depth > 0u)
    {
        mini_os_irq_restore(irq);
        return MINI_OS_OK;
    }
    mini_os_list_remove(&mutex->hold_node);
    mutex->owner = MINI_OS_NULL;
    mini_os_mutex_propagate(current, MINI_OS_PRIORITY, 0, 0u);
    mini_os_irq_restore(irq);

    /* Wake only; caller invokes mini_os_schedule_yield_isr() before ISR exit. */
    return mini_os_semaphore_give_isr(&mutex->semaphore);
}

mini_os_err_t mini_os_mutex_enable_kill(mini_os_mutex_t* mutex)
{
    if (mutex == MINI_OS_NULL)
        return MINI_OS_ERR_INVAL;
    /* Waiters block inside mini_os_semaphore_take(), so report kill as MINI_OS_ERR_TIMEOUT. */
    mini_os_obj_enable_kill_reports_timeout(&mutex->obj);
    return MINI_OS_OK;
}

mini_os_err_t mini_os_mutex_priority_recompute(mini_os_thread_t* thread)
{
    mini_os_irq_t irq;

    if (thread == MINI_OS_NULL)
        return MINI_OS_ERR_INVAL;
    irq = mini_os_irq_save();
    mini_os_mutex_propagate(thread, MINI_OS_PRIORITY, 0, 0u);
    mini_os_irq_restore(irq);
    return MINI_OS_OK;
}

mini_os_bool_t mini_os_mutex_kill_held(mini_os_thread_t* thread)
{
    mini_os_list_t* node;
    mini_os_list_t* next;
    mini_os_bool_t  woken = MINI_OS_FALSE;
    mini_os_irq_t   irq;

    if (thread == MINI_OS_NULL)
        return MINI_OS_FALSE;

    irq = mini_os_irq_save();
    for (node = thread->hold_list.next; node != &thread->hold_list; node = next)
    {
        mini_os_mutex_t* mutex = mini_os_container_of(node, mini_os_mutex_t, hold_node);

        next = node->next;
        /* Fail waiters and republish unit rather than handing over potentially inconsistent state. */
        if (mini_os_mutex_kill_waiters(mutex) != MINI_OS_FALSE)
            woken = MINI_OS_TRUE;
        mini_os_list_remove(&mutex->hold_node);
        mutex->owner = MINI_OS_NULL;
        mutex->depth = 0u;
        mutex->semaphore.count = mutex->semaphore.max_count;
    }
    mini_os_irq_restore(irq);
    return woken;
}

/* Shared heap/static teardown; refuses in-flight calls, in-flight units, or active ownership/waiters
 * unless kill is armed. Reclaimed when the last reference drops. */
static mini_os_err_t mini_os_mutex_delete_common(mini_os_mutex_t* mutex, mini_os_bool_t is_static)
{
    mini_os_bool_t woken = MINI_OS_FALSE;
    mini_os_irq_t  irq;

    if (mutex == MINI_OS_NULL)
        return MINI_OS_ERR_INVAL;
    if (mini_os_obj_is_static(&mutex->obj) != is_static)
        return MINI_OS_ERR_NOTSUPP;

    irq = mini_os_irq_save();
    if (mini_os_obj_user_count(&mutex->obj) > 1u && mini_os_obj_is_kill_enabled(&mutex->obj) == MINI_OS_FALSE)
    {
        mini_os_irq_restore(irq);
        return MINI_OS_ERR_REJECT;
    }
    if (mutex->semaphore.count == 0u && mutex->owner == MINI_OS_NULL && mini_os_list_is_empty(&mutex->semaphore.wait_list))
    {
        /* Unit in flight: handed to a woken taker that has not claimed ownership yet. */
        mini_os_irq_restore(irq);
        return MINI_OS_ERR_REJECT;
    }
    if (!mini_os_list_is_empty(&mutex->semaphore.wait_list) || mutex->owner != MINI_OS_NULL)
    {
        mini_os_thread_t* owner;

        if (mini_os_obj_is_kill_enabled(&mutex->obj) == MINI_OS_FALSE)
        {
            mini_os_irq_restore(irq);
            return MINI_OS_ERR_REJECT;
        }
        woken = mini_os_mutex_kill_waiters(mutex);
        owner = mutex->owner;
        mini_os_list_remove(&mutex->hold_node);
        mutex->owner = MINI_OS_NULL;
        mutex->depth = 0u;
        if (owner != MINI_OS_NULL)
        {
            mini_os_mutex_propagate(owner, MINI_OS_PRIORITY, 0, 0u);
        }
    }
#if MINI_OS_FIND_BY_NAME
    mini_os_list_remove(&mutex->g_list_node);
#endif
    (void)mini_os_obj_request_destroy(&mutex->obj, mutex, sizeof(mini_os_mutex_t));
    mini_os_irq_restore(irq);

    if (woken != MINI_OS_FALSE)
        (void)mini_os_schedule_yield();
    return MINI_OS_OK;
}

mini_os_err_t mini_os_mutex_delete(mini_os_mutex_t* mutex) { return mini_os_mutex_delete_common(mutex, MINI_OS_FALSE); }

mini_os_err_t mini_os_mutex_delete_static(mini_os_mutex_t* mutex) { return mini_os_mutex_delete_common(mutex, MINI_OS_TRUE); }

#if MINI_OS_FIND_BY_NAME
mini_os_mutex_t* mini_os_mutex_find_by_name(const char* name)
{
    mini_os_list_t* node;

    if (name == MINI_OS_NULL)
        return MINI_OS_NULL;
    for (node = g_mutex_list.next; node != &g_mutex_list; node = node->next)
    {
        mini_os_mutex_t* mutex = mini_os_container_of(node, mini_os_mutex_t, g_list_node);

        if (MINI_OS_STRCMP(mutex->semaphore.name, name) == 0)
            return mutex;
    }
    return MINI_OS_NULL;
}
#endif
