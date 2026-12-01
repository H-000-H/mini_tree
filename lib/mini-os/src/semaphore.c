/**
 * @file semaphore.c
 * @author H-000-H
 * @brief Counting and binary semaphore implementation
 * @copyright SPDX-License-Identifier: Apache-2.0
 */
#include <semaphore.h>

#include "minierr.h"
#include <list.h>
#include <memory.h>
#include <mini_config.h>
#include <obj.h>
#include <redef.h>
#include <schedule.h>
#include <thread.h>

#if MINI_OS_FIND_BY_NAME
static mini_os_list_t g_semaphore_list;

/* Initialize global registry before main so static constructors can register semaphores. */
MINI_OS_CONSTRUCTOR(MINI_OS_SEMAPHORE_REGISTRY_CONSTRUCTOR)
void mini_os_semaphore_registry_init(void) { mini_os_list_init(&g_semaphore_list); }
#endif

/* Wake the oldest parked taker and hand it the unit directly. Caller holds IRQ lock. */
static mini_os_bool_t mini_os_semaphore_wake_one(mini_os_semaphore_t* semaphore)
{
    mini_os_thread_t* thread;

    if (mini_os_list_is_empty(&semaphore->wait_list))
        return MINI_OS_FALSE;
    thread = mini_os_container_of(semaphore->wait_list.next, mini_os_thread_t, wait_node);
    mini_os_sync_wake_thread(thread, MINI_OS_TRUE);
    return MINI_OS_TRUE;
}

/* Drain parked takers on destroy. DEAD wakes return OK from park so take() re-checks
 * destroyed state; TIMEOUT wakes fail directly in park. Caller holds IRQ lock. */
static mini_os_bool_t mini_os_semaphore_kill_waiters(mini_os_semaphore_t* semaphore)
{
    return mini_os_sync_wake_all(&semaphore->wait_list, (mini_os_obj_kill_error(&semaphore->obj) == MINI_OS_ERR_DEAD) ? MINI_OS_TRUE : MINI_OS_FALSE);
}

/* Initialize descriptor fields and link into the name registry if enabled. */
static mini_os_err_t mini_os_semaphore_init(mini_os_semaphore_t* semaphore, mini_os_uint16_t max_count, mini_os_uint16_t count, mini_os_bool_t heap_owned, const char* name)
{
    if (semaphore == MINI_OS_NULL || max_count == 0u || count > max_count)
        return MINI_OS_ERR_INVAL;

    mini_os_set_name(semaphore->name, name, MINI_OS_SEMAPHORE_NAME_LEN);
    semaphore->max_count = max_count;
    semaphore->count = count;
    mini_os_obj_init(&semaphore->obj, heap_owned);
    mini_os_list_init(&semaphore->wait_list);

#if MINI_OS_FIND_BY_NAME
    {
        mini_os_irq_t irq = mini_os_irq_save();

        mini_os_list_init(&semaphore->g_list_node);
        mini_os_list_tail(&semaphore->g_list_node, &g_semaphore_list);
        mini_os_irq_restore(irq);
    }
#endif
    return MINI_OS_OK;
}

mini_os_semaphore_t* mini_os_semaphore_create(const char* name, mini_os_uint16_t max_count, mini_os_uint16_t count)
{
    mini_os_semaphore_t* semaphore = (mini_os_semaphore_t*)mini_os_malloc(sizeof(mini_os_semaphore_t));

    if (semaphore == MINI_OS_NULL)
        return MINI_OS_NULL;
    if (mini_os_semaphore_init(semaphore, max_count, count, MINI_OS_TRUE, name) != MINI_OS_OK)
    {
        (void)mini_os_free(semaphore);
        return MINI_OS_NULL;
    }
    return semaphore;
}

mini_os_semaphore_t* mini_os_binary_semaphore_create(const char* name)
{
    mini_os_semaphore_t* semaphore = (mini_os_semaphore_t*)mini_os_malloc(sizeof(mini_os_semaphore_t));

    if (semaphore == MINI_OS_NULL)
        return MINI_OS_NULL;
    if (mini_os_semaphore_init(semaphore, 1u, 1u, MINI_OS_TRUE, name) != MINI_OS_OK)
    {
        (void)mini_os_free(semaphore);
        return MINI_OS_NULL;
    }
    return semaphore;
}

mini_os_semaphore_t* mini_os_semaphore_create_static(const char* name, mini_os_uint16_t max_count, mini_os_uint16_t count, mini_os_semaphore_t* semaphore)
{
    if (semaphore == MINI_OS_NULL)
        return MINI_OS_NULL;
    if (mini_os_semaphore_init(semaphore, max_count, count, MINI_OS_FALSE, name) != MINI_OS_OK)
        return MINI_OS_NULL;
    return semaphore;
}

mini_os_semaphore_t* mini_os_binary_semaphore_create_static(const char* name, mini_os_semaphore_t* semaphore)
{
    if (semaphore == MINI_OS_NULL)
        return MINI_OS_NULL;
    if (mini_os_semaphore_init(semaphore, 1u, 1u, MINI_OS_FALSE, name) != MINI_OS_OK)
        return MINI_OS_NULL;
    return semaphore;
}

mini_os_err_t mini_os_semaphore_to_binary(mini_os_semaphore_t* semaphore)
{
    mini_os_err_t ret = MINI_OS_OK;
    mini_os_irq_t irq;

    if (semaphore == MINI_OS_NULL)
        return MINI_OS_ERR_INVAL;

    irq = mini_os_irq_save();
    /* Reject if any unit is held or waiters are parked; shrinking capacity would drop owed gives. */
    if (semaphore->count != semaphore->max_count || !mini_os_list_is_empty(&semaphore->wait_list))
    {
        ret = MINI_OS_ERR_BUSY;
    }
    else
    {
        semaphore->max_count = 1u;
        semaphore->count = 1u;
    }
    mini_os_irq_restore(irq);
    return ret;
}

mini_os_err_t mini_os_semaphore_to_counting(mini_os_semaphore_t* semaphore, mini_os_uint16_t max_count)
{
    mini_os_err_t ret = MINI_OS_OK;
    mini_os_irq_t irq;

    if (semaphore == MINI_OS_NULL || max_count < 2u)
        return MINI_OS_ERR_INVAL;

    irq = mini_os_irq_save();
    if (semaphore->max_count != 1u)
    {
        ret = MINI_OS_ERR_NOTSUPP;
    }
    else
    {
        /* Keep count intact: widening never loses an in-flight or published unit. */
        semaphore->max_count = max_count;
    }
    mini_os_irq_restore(irq);
    return ret;
}

/* Shared heap/static teardown. Refuses in-flight users or parked takers unless kill is armed;
 * wake + request_destroy execute atomically so no new take() can slip in. */
static mini_os_err_t mini_os_semaphore_delete_common(mini_os_semaphore_t* semaphore, mini_os_bool_t is_static)
{
    mini_os_irq_t  irq;
    mini_os_bool_t killed = MINI_OS_FALSE;

    if (semaphore == MINI_OS_NULL)
        return MINI_OS_ERR_INVAL;
    if (mini_os_obj_is_static(&semaphore->obj) != is_static)
        return MINI_OS_ERR_NOTSUPP;

    irq = mini_os_irq_save();
    if (mini_os_obj_user_count(&semaphore->obj) > 1u && mini_os_obj_is_kill_enabled(&semaphore->obj) == MINI_OS_FALSE)
    {
        mini_os_irq_restore(irq);
        return MINI_OS_ERR_REJECT;
    }
    if (!mini_os_list_is_empty(&semaphore->wait_list))
    {
        if (mini_os_obj_is_kill_enabled(&semaphore->obj) == MINI_OS_FALSE)
        {
            mini_os_irq_restore(irq);
            return MINI_OS_ERR_REJECT;
        }
        killed = mini_os_semaphore_kill_waiters(semaphore);
    }
#if MINI_OS_FIND_BY_NAME
    mini_os_list_remove(&semaphore->g_list_node);
#endif
    (void)mini_os_obj_request_destroy(&semaphore->obj, semaphore, sizeof(mini_os_semaphore_t));
    mini_os_irq_restore(irq);

    if (killed != MINI_OS_FALSE)
        (void)mini_os_schedule_yield();
    return MINI_OS_OK;
}

mini_os_err_t mini_os_semaphore_delete(mini_os_semaphore_t* semaphore) { return mini_os_semaphore_delete_common(semaphore, MINI_OS_FALSE); }

mini_os_err_t mini_os_semaphore_delete_static(mini_os_semaphore_t* semaphore) { return mini_os_semaphore_delete_common(semaphore, MINI_OS_TRUE); }

mini_os_err_t mini_os_semaphore_enable_kill(mini_os_semaphore_t* semaphore)
{
    if (semaphore == MINI_OS_NULL)
        return MINI_OS_ERR_INVAL;
    /* Report MINI_OS_ERR_DEAD to killed takers (matching queue and event group). */
    mini_os_obj_enable_kill(&semaphore->obj);
    return MINI_OS_OK;
}

mini_os_err_t mini_os_semaphore_get_count(mini_os_semaphore_t* semaphore, mini_os_uint16_t* count)
{
    mini_os_irq_t irq;

    if (semaphore == MINI_OS_NULL || count == MINI_OS_NULL)
        return MINI_OS_ERR_INVAL;

    irq = mini_os_irq_save();
    *count = semaphore->count;
    mini_os_irq_restore(irq);
    return MINI_OS_OK;
}

mini_os_err_t mini_os_semaphore_take(mini_os_semaphore_t* semaphore, mini_os_tick_t timeout_tick)
{
    mini_os_err_t err;
    mini_os_err_t parked;
    mini_os_irq_t irq;

    if (semaphore == MINI_OS_NULL)
        return MINI_OS_ERR_INVAL;
    err = mini_os_obj_acquire(&semaphore->obj);
    if (err != MINI_OS_OK)
        return err;

    irq = mini_os_irq_save();
    if (semaphore->count > 0u)
    {
        semaphore->count--;
        mini_os_irq_restore(irq);
        err = MINI_OS_OK;
    }
    else if (timeout_tick == 0)
    {
        mini_os_irq_restore(irq);
        err = MINI_OS_ERR_AGAIN;
    }
    else if (mini_os_thread_get_current() == MINI_OS_NULL)
    {
        mini_os_irq_restore(irq);
        err = MINI_OS_ERR_INVAL;
    }
    else
    {
        /* Park atomically under IRQ lock; give() hands the unit directly so count is untouched. */
        parked = mini_os_sync_wait_park(&semaphore->wait_list, 0u, timeout_tick, irq, &semaphore->obj, semaphore, sizeof(mini_os_semaphore_t));
        /* Kill-delete wakes with OK so we can distinguish object destruction from a timeout. */
        if (parked == MINI_OS_OK && mini_os_obj_is_destroyed(&semaphore->obj) != MINI_OS_FALSE)
        {
            err = MINI_OS_ERR_DEAD;
        }
        else
        {
            err = parked;
        }
    }
    mini_os_obj_release(&semaphore->obj, semaphore, sizeof(mini_os_semaphore_t));
    return err;
}

mini_os_err_t mini_os_semaphore_try_take(mini_os_semaphore_t* semaphore) { return mini_os_semaphore_take(semaphore, 0); }

mini_os_err_t mini_os_semaphore_give(mini_os_semaphore_t* semaphore)
{
    mini_os_bool_t woken;
    mini_os_irq_t  irq;

    if (semaphore == MINI_OS_NULL)
        return MINI_OS_ERR_INVAL;

    irq = mini_os_irq_save();
    woken = mini_os_semaphore_wake_one(semaphore);
    if (woken != MINI_OS_FALSE)
    {
        mini_os_irq_restore(irq);
        (void)mini_os_schedule_yield();
        return MINI_OS_OK;
    }
    if (semaphore->count >= semaphore->max_count)
    {
        mini_os_irq_restore(irq);
        return MINI_OS_ERR_BUSY;
    }
    semaphore->count++;
    mini_os_irq_restore(irq);
    return MINI_OS_OK;
}

mini_os_err_t mini_os_semaphore_give_isr(mini_os_semaphore_t* semaphore)
{
    mini_os_bool_t woken;
    mini_os_irq_t  irq;

    if (semaphore == MINI_OS_NULL)
        return MINI_OS_ERR_INVAL;

    irq = mini_os_irq_save();
    woken = mini_os_semaphore_wake_one(semaphore);
    if (woken != MINI_OS_FALSE)
    {
        mini_os_irq_restore(irq);
        return MINI_OS_OK;
    }
    if (semaphore->count >= semaphore->max_count)
    {
        mini_os_irq_restore(irq);
        return MINI_OS_ERR_BUSY;
    }
    semaphore->count++;
    mini_os_irq_restore(irq);
    return MINI_OS_OK;
}

#if MINI_OS_FIND_BY_NAME
mini_os_semaphore_t* mini_os_semaphore_find_by_name(const char* name)
{
    mini_os_list_t* node;

    if (name == MINI_OS_NULL)
        return MINI_OS_NULL;
    for (node = g_semaphore_list.next; node != &g_semaphore_list; node = node->next)
    {
        mini_os_semaphore_t* semaphore = mini_os_container_of(node, mini_os_semaphore_t, g_list_node);

        if (MINI_OS_STRCMP(semaphore->name, name) == 0)
            return semaphore;
    }
    return MINI_OS_NULL;
}
#endif
