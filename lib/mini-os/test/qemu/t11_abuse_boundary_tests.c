/* phase 11: abuse_boundary_tests */
#include "fixtures.h"

void t11_run(void)
{
    MT_LOG_INFO("st", "==== abuse / high-frequency boundaries ====");

    /* A1. 信号量超发：无 waiter 时狂 give，计数不得超过 max */
    {
        mini_os_semaphore_t *sm = mini_os_semaphore_create("ov", 4U, 0U);
        mini_os_uint16_t     cnt = 0;
        int                  ok = 0, bad = 0;

        if (sm != NULL)
        {
            for (int i = 0; i < 50; i++)
            {
                if (mini_os_semaphore_give(sm) == 0) ok++; else bad++;
            }
            (void)mini_os_semaphore_get_count(sm, &cnt);
            MT_LOG_INFO("st", "sem over-give: ok=%d rejected=%d final count=%u (max 4)", ok, bad, cnt);
            CHECK("sem over-give: count capped at max", cnt == 4U);
            CHECK("sem over-give: excess rejected", bad == 46);
            (void)mini_os_semaphore_delete(sm);
        }
    }

    /* A2. 多线程并发 give（无 take）：成功次数不得超过 max */
    {
        mini_os_thread_t *th[4];
        mini_os_uint16_t  cnt = 0;

        g_ab_sem = mini_os_semaphore_create("cc", 8U, 0U);
        g_abuse_ok = g_abuse_bad = 0;
        for (int i = 0; i < 4; i++)
            th[i] = mini_os_thread_create("sp", 448U, 5U, sem_spammer, NULL);
        (void)mini_os_thread_delay_ms(300U);
        (void)mini_os_semaphore_get_count(g_ab_sem, &cnt);
        MT_LOG_INFO("st", "concurrent give: ok=%u rejected=%u count=%u (max 8)",
                    g_abuse_ok, g_abuse_bad, cnt);
        CHECK("concurrent give: count never exceeds max", cnt <= 8U);
        CHECK("concurrent give: at most max succeeded", g_abuse_ok <= 8U);
        CHECK("concurrent give: no lost gives", (g_abuse_ok + g_abuse_bad) == 400U);
        for (int i = 0; i < 4; i++) (void)mini_os_thread_delete(th[i]);
        (void)mini_os_semaphore_delete(g_ab_sem);
    }

    /* A3. 信号量 API 滥用 */
    CHECK("sem give NULL -> INVAL", mini_os_semaphore_give(NULL) == MINI_OS_ERR_INVAL);
    CHECK("sem delete NULL -> INVAL", mini_os_semaphore_delete(NULL) == MINI_OS_ERR_INVAL);

    /* B1. 互斥量乱释放：未持有直接 unlock */
    {
        mini_os_mutex_t *m = mini_os_mutex_create("mu");
        if (m != NULL)
        {
            CHECK("mutex unlock without lock is rejected", mini_os_mutex_unlock(m) != 0);
            CHECK("mutex double unlock rejected",
                  (mini_os_mutex_lock(m, 10U) == 0) && (mini_os_mutex_unlock(m) == 0) &&
                  (mini_os_mutex_unlock(m) != 0));
            (void)mini_os_mutex_delete(m);
        }
    }

    /* B2. 递归锁解锁次数超过加锁次数 */
    {
        mini_os_mutex_t *r = mini_os_mutex_recursive_create("ru");
        if (r != NULL)
        {
            (void)mini_os_mutex_lock(r, 10U);
            (void)mini_os_mutex_lock(r, 10U);
            (void)mini_os_mutex_unlock(r);
            (void)mini_os_mutex_unlock(r);
            CHECK("recursive over-unlock rejected", mini_os_mutex_unlock(r) != 0);
            (void)mini_os_mutex_delete(r);
        }
    }

    /* B3. 跨线程解锁（非 owner） */
    {
        mini_os_thread_t *h, *f;
        g_ab_mx = mini_os_mutex_create("xo");
        g_ab_held = 0;
        g_ab_foreign_ret = -999;
        h = mini_os_thread_create("mh", 448U, 6U, mx_holder, NULL);
        f = mini_os_thread_create("mf", 448U, 5U, mx_foreign, NULL);
        (void)mini_os_thread_delay_ms(150U);
        MT_LOG_INFO("st", "foreign unlock ret=%d (owner still holds)", g_ab_foreign_ret);
        CHECK("foreign unlock rejected", g_ab_foreign_ret != 0);
        CHECK("owner still owns after foreign unlock attempt",
              mini_os_mutex_lock(g_ab_mx, 0U) != 0);
        (void)mini_os_thread_delete(h);
        (void)mini_os_thread_delete(f);
    }

    /* C. 大规模平凡创建/删除（每类 200 轮），最后校验堆回归 */
    {
        size_t base = mini_os_heap_free_space();
        int    i, bad = 0;

        for (i = 0; i < 200; i++)
        {
            mini_os_thread_t *t = mini_os_thread_create("c", 320U, 7U, churn_worker, NULL);
            if (t == NULL) { bad++; continue; }
            (void)mini_os_thread_delete(t);
        }
        CHECK("churn: 200 thread create+delete", bad == 0);

        bad = 0;
        for (i = 0; i < 200; i++)
        {
            mini_os_queue_t *q = mini_os_queue_create("cq", sizeof(uint32_t), 8U);
            uint32_t         v = (uint32_t)i;
            if (q == NULL) { bad++; continue; }
            for (int k = 0; k < 8; k++) (void)mini_os_queue_send(q, &v, 0U);
            while (mini_os_queue_receive(q, &v, 0U) == 0) { }
            (void)mini_os_queue_delete(q);
        }
        CHECK("churn: 200 queue create/fill/drain/delete", bad == 0);

        bad = 0;
        for (i = 0; i < 200; i++)
        {
            mini_os_event_group_t *e = mini_os_event_group_create(0U, MINI_OS_EVENT_OR_TYPE);
            mini_os_uint32_t       got = 0;
            if (e == NULL) { bad++; continue; }
            (void)mini_os_event_group_set(e, 0x1U);
            (void)mini_os_event_group_wait(e, 0x1U, 10U, &got);
            (void)mini_os_event_group_delete(e);
        }
        CHECK("churn: 200 event create/set/wait/delete", bad == 0);

        bad = 0;
        for (i = 0; i < 200; i++)
        {
            mini_os_timer_t *t = mini_os_timer_create("ct", tmr_flip_cb, NULL, 5U,
                                                      MINI_OS_TIMER_FLAG_PERIODIC,
                                                      MINI_OS_TIMER_FLAG_HARD);
            if (t == NULL) { bad++; continue; }
            (void)mini_os_timer_start(t);
            (void)mini_os_timer_stop(t);
            (void)mini_os_timer_delete(t);
        }
        CHECK("churn: 200 timer create/start/stop/delete", bad == 0);

        (void)mini_os_thread_delay_ms(100U);   /* 让 idle 收尸 */
        {
            size_t now = mini_os_heap_free_space();
            MT_LOG_INFO("st", "churn heap: base=%u now=%u delta=%d",
                        (unsigned)base, (unsigned)now, (int)now - (int)base);
            CHECK("churn: heap restored (<1KB)", (int)base - (int)now < 1024);
        }
    }

    /* D. 事件组高频使用：ISR 高频 set + 线程 wait/clear */
    {
        mini_os_event_group_t *e = mini_os_event_group_create(0U, MINI_OS_EVENT_OR_TYPE);
        mini_os_timer_t       *t;
        mini_os_thread_t      *w;

        g_ev_busy = e;
        g_ev_isr_cnt = g_ev_thread_cnt = 0;
        w = mini_os_thread_create("ew", 512U, 4U, ev_waiter, NULL);
        t = mini_os_timer_create("ev", ev_isr_cb, NULL, 5U,
                                 MINI_OS_TIMER_FLAG_PERIODIC, MINI_OS_TIMER_FLAG_HARD);
        if (e && w && t)
        {
            (void)mini_os_timer_start(t);
            (void)mini_os_thread_delay_ms(300U);
            (void)mini_os_timer_stop(t);
            (void)mini_os_thread_delay_ms(50U);
            MT_LOG_INFO("st", "event busy: isr_sets=%u thread_waits=%u",
                        g_ev_isr_cnt, g_ev_thread_cnt);
            CHECK("event busy: ISR set many times", g_ev_isr_cnt >= 20U);
            CHECK("event busy: thread consumed most of them",
                  g_ev_thread_cnt + 2U >= g_ev_isr_cnt || g_ev_thread_cnt >= 20U);
            (void)mini_os_timer_delete(t);
            (void)mini_os_thread_delete(w);
        }
        if (e) (void)mini_os_event_group_delete(e);
    }

    /* E. 定时器高频 start/stop 翻转 */
    {
        mini_os_timer_t *t = mini_os_timer_create("flip", tmr_flip_cb, NULL, 3U,
                                                  MINI_OS_TIMER_FLAG_PERIODIC,
                                                  MINI_OS_TIMER_FLAG_HARD);
        int bad = 0;
        if (t != NULL)
        {
            g_tmr_flip_cnt = 0;
            for (int i = 0; i < 100; i++)
            {
                if (mini_os_timer_start(t) != 0) bad++;
                (void)mini_os_thread_delay_ms(5U);   /* 窗口必须长于周期(3 tick)才会触发 */
                if (mini_os_timer_stop(t) != 0) bad++;
            }
            MT_LOG_INFO("st", "timer flip: 100 start/stop cycles, bad=%d fired=%u",
                        bad, g_tmr_flip_cnt);
            CHECK("timer flip: no failures", bad == 0);
            CHECK("timer flip: fired during active windows", g_tmr_flip_cnt > 0U);
            (void)mini_os_timer_delete(t);
        }
    }
}
