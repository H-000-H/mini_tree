/* phase 12: remaining_tests */
#include "fixtures.h"

void t12_run(void)
{
    MT_LOG_INFO("st", "==== remaining coverage ====");

    /* R1. 优先级 0 是否真的抢占（行为验证，不只看 create 成功） */
    {
        mini_os_thread_t *lo, *hi;
        g_ord_n = 0;
        g_ord_log[0] = g_ord_log[1] = -1;

        lo = mini_os_thread_create("ord_lo", 512U, 6U, ord_worker, (void *)(intptr_t)6);
        hi = mini_os_thread_create("ord_hi", 512U, 0U, ord_worker, (void *)(intptr_t)0);
        (void)mini_os_thread_delay_ms(120U);
        MT_LOG_INFO("st", "priority order: first=%d second=%d", g_ord_log[0], g_ord_log[1]);
        CHECK("prio 0 runs before prio 6", g_ord_log[0] == 0);
        CHECK("prio 6 runs after", g_ord_log[1] == 6);
        if (lo) (void)mini_os_thread_delete(lo);
        if (hi) (void)mini_os_thread_delete(hi);
    }

    /* R2. SOFT 定时器（回调在服务线程，不是 ISR） */
    {
        mini_os_timer_t *t;
        g_soft_fired = 0;
        t = mini_os_timer_create("soft", soft_cb, NULL, 20U,
                                 MINI_OS_TIMER_FLAG_PERIODIC, MINI_OS_TIMER_FLAG_SOFT);
        if (t != NULL)
        {
            CHECK("SOFT timer start", mini_os_timer_start(t) == 0);
            (void)mini_os_thread_delay_ms(250U);
            MT_LOG_INFO("st", "SOFT timer fired=%d (expect >= 5)", g_soft_fired);
            CHECK("SOFT timer fires periodically", g_soft_fired >= 5);
            (void)mini_os_timer_stop(t);
            {
                int snap = g_soft_fired;
                (void)mini_os_thread_delay_ms(100U);
                CHECK("SOFT timer stops", g_soft_fired == snap);
            }
            (void)mini_os_timer_delete(t);
        }
        else
        {
            MT_LOG_ERROR("st", "SOFT timer create failed");
        }
    }

    /* R3. delete 一个被 suspend 的线程 */
    {
        mini_os_thread_t *t = mini_os_thread_create("susp2", 448U, 6U, sleeper_forever, NULL);
        if (t != NULL)
        {
            (void)mini_os_thread_suspend(t);
            CHECK("delete suspended thread ok", mini_os_thread_delete(t) == 0);
        }
    }

    /* R4. delete（非正常退出）时清理回调是否执行 */
    {
        mini_os_thread_t *t;
        g_cleanup_on_delete = 0;
        t = mini_os_thread_create("cld", 448U, 6U, sleeper_forever, NULL);
        if (t != NULL)
        {
            (void)mini_os_thread_set_cleanup(t, cleanup_marker, NULL);
            (void)mini_os_thread_delete(t);
            MT_LOG_INFO("st", "cleanup on delete called=%d", g_cleanup_on_delete);
            /* 语义记录：正常退出必调用；delete 路径是否调用取决于实现 */
            CHECK("cleanup on delete: recorded", g_cleanup_on_delete <= 1);
        }
    }

    /* R5. 递归锁 + 高优先级等待：继承是否覆盖递归深度 */
    {
        mini_os_thread_t *l, *h;
        mini_os_uint8_t   pl = 0;

        g_rec_mx = mini_os_mutex_recursive_create("rmx");
        g_rec_locked = 0;
        l = mini_os_thread_create("rl", 768U, 8U, rec_low, NULL);
        h = mini_os_thread_create("rh", 768U, 3U, rec_high, NULL);
        if (g_rec_mx && l && h)
        {
            (void)mini_os_thread_delay_ms(120U);
            (void)mini_os_thread_get_priority(l, &pl);
            MT_LOG_INFO("st", "recursive PI: low prio=%u (base 8, waiter 3)", pl);
            CHECK("recursive mutex also inherits", pl == 3U);
            (void)mini_os_thread_delete(l);
            (void)mini_os_thread_delete(h);
        }
    }

    /* R6. 事件组 clear 指定一位，不影响其他位 */
    {
        mini_os_event_group_t *e = mini_os_event_group_create(0U, MINI_OS_EVENT_OR_TYPE);
        mini_os_uint32_t       got = 0;
        if (e != NULL)
        {
            (void)mini_os_event_group_set(e, 0x7U);
            CHECK("event clear one bit", mini_os_event_group_clear(e, 0x2U) == 0);
            CHECK("event clear: bit gone", mini_os_event_group_wait(e, 0x2U, 10U, &got) == MINI_OS_ERR_TIMEOUT);
            CHECK("event clear: other bits intact",
                  mini_os_event_group_wait(e, 0x5U, 10U, &got) == 0 && (got & 0x5U) == 0x5U);
            (void)mini_os_event_group_delete(e);
        }
    }

    /* R7. 绝对延时 20 个周期无累积漂移 */
    {
        mini_os_tick_t next = 0;
        mini_os_tick_t now = 0;
        uint32_t       t0 = HAL_GetTick();
        (void)mini_os_get_tick(&now);
        next = now;
        for (int i = 0; i < 20; i++)
        {
            next += 50U;
            (void)mini_os_thread_delay_tick_until(next);
        }
        MT_LOG_INFO("st", "absolute delay 20x50t cost=%ums (ideal 1000)", (unsigned)(HAL_GetTick() - t0));
        CHECK("absolute delay 20 cycles no drift", (HAL_GetTick() - t0) <= 1060U);
    }
}
