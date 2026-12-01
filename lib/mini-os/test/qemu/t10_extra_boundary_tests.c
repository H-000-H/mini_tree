/* phase 10: extra_boundary_tests */
#include "fixtures.h"

void t10_run(void)
{
    MT_LOG_INFO("st", "==== extra boundaries ====");

    /* A. NULL / 非法参数 */
    CHECK("null: sem take NULL -> INVAL", mini_os_semaphore_take(NULL, 10U) == MINI_OS_ERR_INVAL);
    CHECK("null: mutex lock NULL -> INVAL", mini_os_mutex_lock(NULL, 10U) == MINI_OS_ERR_INVAL);
    CHECK("null: queue recv NULL -> INVAL", mini_os_queue_receive(NULL, NULL, 10U) == MINI_OS_ERR_INVAL);
    CHECK("null: thread delete NULL -> INVAL", mini_os_thread_delete(NULL) == MINI_OS_ERR_INVAL);
    CHECK("self: join self -> INVAL",
          mini_os_thread_join(mini_os_thread_get_current(), NULL, 0U) == MINI_OS_ERR_INVAL);
    CHECK("delay 0 returns immediately", mini_os_thread_delay_ms(0U) == 0);

    /* B. 创建参数边界（记录实际返回值，不预设语义） */
    {
        mini_os_thread_t *t0 = mini_os_thread_create("p0", 320U, 0U, churn_worker, NULL);
        mini_os_thread_t *t2 = mini_os_thread_create("pbig", 320U, 250U, churn_worker, NULL);
        mini_os_thread_t *ts = mini_os_thread_create("psm", 64U, 5U, churn_worker, NULL);
        mini_os_thread_t *tn = mini_os_thread_create(NULL, 320U, 5U, churn_worker, NULL);
        MT_LOG_INFO("st", "create edge: prio0=%s prio250=%s stack64=%s unnamed=%s",
                    t0 ? "ok" : "NULL", t2 ? "ok" : "NULL",
                    ts ? "ok" : "NULL", tn ? "ok" : "NULL");
        /* 约定：数字越小优先级越高，0 = 最高，idle 固定 MINI_OS_PRIORITY-1 = 31 */
        CHECK("create: prio 0 is legal (highest)", t0 != NULL);
        CHECK("create: prio 250 rejected (>= 32)", t2 == NULL);
        CHECK("create: stack 64 rejected", ts == NULL);
        CHECK("create: unnamed thread allowed", tn != NULL);
        if (t0) (void)mini_os_thread_delete(t0);
        if (t2) (void)mini_os_thread_delete(t2);
        if (ts) (void)mini_os_thread_delete(ts);
        if (tn) (void)mini_os_thread_delete(tn);
    }
    {
        mini_os_queue_t *q0 = mini_os_queue_create("q0", 4U, 0U);
        mini_os_queue_t *q1 = mini_os_queue_create("q1", 0U, 4U);
        MT_LOG_INFO("st", "queue edge: depth0=%s msg0=%s", q0 ? "ok" : "NULL", q1 ? "ok" : "NULL");
        if (q0) (void)mini_os_queue_delete(q0);
        if (q1) (void)mini_os_queue_delete(q1);
    }

    /* C. timeout 0 走 AGAIN 分支（与 TIMEOUT 区分） */
    {
        mini_os_semaphore_t *sm = mini_os_semaphore_create("ag", 2U, 0U);
        mini_os_queue_t     *q  = mini_os_queue_create("aq", sizeof(uint32_t), 2U);
        uint32_t             v  = 0;
        if (sm != NULL)
        {
            CHECK("try_take empty -> AGAIN", mini_os_semaphore_try_take(sm) == MINI_OS_ERR_AGAIN);
            CHECK("take(0) empty -> AGAIN", mini_os_semaphore_take(sm, 0U) == MINI_OS_ERR_AGAIN);
            (void)mini_os_semaphore_delete(sm);
        }
        if (q != NULL)
        {
            CHECK("queue recv(0) empty -> AGAIN", mini_os_queue_receive(q, &v, 0U) == MINI_OS_ERR_AGAIN);
            (void)mini_os_queue_send(q, &v, 0U);
            (void)mini_os_queue_send(q, &v, 0U);
            CHECK("queue send(0) full -> AGAIN", mini_os_queue_send(q, &v, 0U) == MINI_OS_ERR_AGAIN);
            (void)mini_os_queue_delete(q);
        }
    }

    /* D. 事件组 WHOLE / auto-clear 语义 */
    {
        mini_os_event_group_t *ew = mini_os_event_group_create(0U, MINI_OS_EVENT_WHOLE_TYPE);
        mini_os_uint32_t       got = 0;
        if (ew != NULL)
        {
            /* WHOLE 语义：set() 是"覆盖状态"而非累积位（event.c: WHOLE: the flags are replaced） */
            (void)mini_os_event_group_set(ew, 0x1U);
            CHECK("event WHOLE: partial bits -> timeout",
                  mini_os_event_group_wait(ew, 0x3U, 20U, &got) == MINI_OS_ERR_TIMEOUT);
            CHECK("event WHOLE: partial mask still satisfiable",
                  mini_os_event_group_wait(ew, 0x1U, 20U, &got) == 0 && (got & 0x1U));
            (void)mini_os_event_group_set(ew, 0x2U);           /* 覆盖掉 0x1 */
            CHECK("event WHOLE: set replaces previous state",
                  mini_os_event_group_wait(ew, 0x1U, 20U, &got) == MINI_OS_ERR_TIMEOUT);
            (void)mini_os_event_group_set(ew, 0x3U);           /* 一次给全 */
            CHECK("event WHOLE: all bits -> ok",
                  mini_os_event_group_wait(ew, 0x3U, 20U, &got) == 0 && (got & 0x3U) == 0x3U);
            (void)mini_os_event_group_delete(ew);
        }

        {
            mini_os_event_group_t *ec = mini_os_event_group_create(0U, MINI_OS_EVENT_OR_TYPE);
            if (ec != NULL)
            {
                (void)mini_os_event_group_set_auto_clear(ec, MINI_OS_TRUE);
                (void)mini_os_event_group_set(ec, 0x4U);
                CHECK("event auto-clear: first wait ok",
                      mini_os_event_group_wait(ec, 0x4U, 20U, &got) == 0);
                CHECK("event auto-clear: bit cleared after wait",
                      mini_os_event_group_wait(ec, 0x4U, 20U, &got) == MINI_OS_ERR_TIMEOUT);
                (void)mini_os_event_group_delete(ec);
            }
        }
    }

    /* E. 递归互斥深度 50 层 */
    {
        mini_os_mutex_t *r = mini_os_mutex_recursive_create("deep");
        if (r != NULL)
        {
            int i, ok = 1;
            for (i = 0; i < 50; i++) if (mini_os_mutex_lock(r, 10U) != 0) { ok = 0; break; }
            MT_LOG_INFO("st", "recursive 50 deep: %s", ok ? "all locked" : "stopped early");
            CHECK("recursive 50 locks ok", ok == 1);
            if (ok)
            {
                for (i = 0; i < 50; i++) (void)mini_os_mutex_unlock(r);
                CHECK("recursive 50 unlocks ok", mini_os_mutex_unlock(r) != 0);
            }
        }
    }

    /* F. 对象池耗尽：信号量创建到失败，删一半再建 */
    {
        enum { MAX_SEM = 4096 };
        static mini_os_semaphore_t *pool[MAX_SEM];
        size_t base = mini_os_heap_free_space();
        int    n = 0, again = 0;

        /* 对象按堆分配、无固定槽位：一路建到堆耗尽 */
        while (n < MAX_SEM)
        {
            pool[n] = mini_os_semaphore_create("px", 2U, 0U);
            if (pool[n] == NULL) break;
            n++;
        }
        MT_LOG_INFO("st", "object pool: %d semaphores before heap exhaustion (cap %d)", n, MAX_SEM);
        CHECK("object pool: creates at least 200", n >= 200);
        for (int i = 0; i < n / 2; i++)
        {
            (void)mini_os_semaphore_delete(pool[i]);
            pool[i] = NULL;
        }
        for (int i = 0; i < n / 2; i++)
        {
            pool[i] = mini_os_semaphore_create("py", 2U, 0U);
            if (pool[i] != NULL) again++;
        }
        MT_LOG_INFO("st", "object pool: recreated %d/%d after freeing half", again, n / 2);
        CHECK("object pool: freed slots reusable", again == n / 2);
        for (int i = 0; i < n / 2; i++) if (pool[i]) (void)mini_os_semaphore_delete(pool[i]);
        for (int i = n / 2; i < n; i++) if (pool[i]) (void)mini_os_semaphore_delete(pool[i]);
        MT_LOG_INFO("st", "object pool: heap base=%u after-all-free=%u",
                    (unsigned)base, (unsigned)mini_os_heap_free_space());
        CHECK("object pool: all freed, heap restored",
              mini_os_heap_free_space() >= base - 64U);
    }

    /* G. 堆随机压力 + 内容完整性 */
    {
        enum { SLOTS = 16, ROUNDS = 400 };
        static uint8_t *blk[SLOTS];
        static uint32_t sz[SLOTS];
        uint32_t seed = 0x12345678U;
        int      corrupt = 0, alloc_fail = 0;
        size_t   h0 = mini_os_heap_free_space();

        memset(blk, 0, sizeof(blk));
        for (int r = 0; r < ROUNDS; r++)
        {
            int i = (int)((seed = seed * 1103515245U + 12345U) >> 16) % SLOTS;
            if (blk[i] != NULL)
            {
                /* 校验 pattern 未被踩 */
                for (uint32_t k = 0; k < sz[i]; k++)
                {
                    if (blk[i][k] != (uint8_t)(k + i)) { corrupt++; break; }
                }
                (void)mini_os_free(blk[i]);
                blk[i] = NULL;
            }
            else
            {
                uint32_t n = 16U + ((seed >> 8) % 240U);
                blk[i] = (uint8_t *)mini_os_malloc(n);
                if (blk[i] == NULL) { alloc_fail++; continue; }
                sz[i] = n;
                for (uint32_t k = 0; k < n; k++) blk[i][k] = (uint8_t)(k + i);
            }
        }
        for (int i = 0; i < SLOTS; i++)
        {
            if (blk[i] != NULL)
            {
                for (uint32_t k = 0; k < sz[i]; k++)
                    if (blk[i][k] != (uint8_t)(k + i)) { corrupt++; break; }
                (void)mini_os_free(blk[i]);
            }
        }
        MT_LOG_INFO("st", "heap random: corrupt=%d alloc_fail=%d", corrupt, alloc_fail);
        CHECK("heap random: no corruption", corrupt == 0);
        CHECK("heap random: no leak after free-all", mini_os_heap_free_space() >= h0 - 64U);
    }

    /* H. PI 链：L(8) 持 c1，M(5) 持 c2 等 c1，H(3) 等 c2 → L 应升到 3 */
    {
        mini_os_thread_t *l, *m, *h;
        mini_os_uint8_t   pl = 0, pm = 0;

        g_c1 = mini_os_mutex_create("c1");
        g_c2 = mini_os_mutex_create("c2");
        g_chain_stage = 0;
        l = mini_os_thread_create("cl", 768U, 8U, chain_low, NULL);
        m = mini_os_thread_create("cm", 768U, 5U, chain_mid, NULL);
        h = mini_os_thread_create("ch", 768U, 3U, chain_high, NULL);
        CHECK("PI chain: threads created", l && m && h);
        if (l && m && h)
        {
            (void)mini_os_thread_delay_ms(120U);
            (void)mini_os_thread_get_priority(l, &pl);
            (void)mini_os_thread_get_priority(m, &pm);
            MT_LOG_INFO("st", "PI chain: low prio=%u (base 8) mid prio=%u (base 5)", pl, pm);
            CHECK("PI chain: low inherits 3 through mid", pl == 3U);
            CHECK("PI chain: mid inherits 3 from high", pm == 3U);
            (void)mini_os_thread_delete(l);
            (void)mini_os_thread_delete(m);
            (void)mini_os_thread_delete(h);
        }
    }

    /* I. 定时器：重复 start + 删除运行中的定时器 */
    {
        mini_os_timer_t *t;
        g_timer_fired = 0;
        t = mini_os_timer_create("rst", timer_cb, NULL, 30U,
                                 MINI_OS_TIMER_FLAG_ONE_SHOT, MINI_OS_TIMER_FLAG_HARD);
        if (t != NULL)
        {
            (void)mini_os_timer_start(t);
            (void)mini_os_timer_start(t);   /* 运行中重复 start */
            (void)mini_os_thread_delay_ms(120U);
            MT_LOG_INFO("st", "timer restart: fired=%d (expect 1)", g_timer_fired);
            CHECK("timer restart does not double-fire", g_timer_fired <= 1);
            (void)mini_os_timer_delete(t);
        }

        g_timer_fired = 0;
        t = mini_os_timer_create("del", timer_cb, NULL, 20U,
                                 MINI_OS_TIMER_FLAG_PERIODIC, MINI_OS_TIMER_FLAG_HARD);
        if (t != NULL)
        {
            (void)mini_os_timer_start(t);
            (void)mini_os_thread_delay_ms(60U);
            CHECK("delete running timer ok", mini_os_timer_delete(t) == 0);
            {
                int snap = g_timer_fired;
                (void)mini_os_thread_delay_ms(100U);
                MT_LOG_INFO("st", "delete running timer: %d -> %d", snap, g_timer_fired);
                CHECK("deleted timer stops firing", g_timer_fired == snap);
            }
        }
    }

    /* J. ISR → 线程唤醒延迟 */
    {
        mini_os_thread_t *w;
        mini_os_timer_t  *t;

        g_wk_sem = mini_os_semaphore_create("wk", 2U, 0U);
        g_isr_tick = g_wake_tick = 0;
        w = mini_os_thread_create("wkr", 448U, 4U, wake_waiter, NULL);
        t = mini_os_timer_create("isrw", wake_isr, NULL, 50U,
                                 MINI_OS_TIMER_FLAG_ONE_SHOT, MINI_OS_TIMER_FLAG_HARD);
        if (g_wk_sem && w && t)
        {
            (void)mini_os_timer_start(t);
            (void)mini_os_thread_delay_ms(150U);
            MT_LOG_INFO("st", "ISR wake latency: isr=%u wake=%u delta=%dms",
                        (unsigned)g_isr_tick, (unsigned)g_wake_tick,
                        (int)(g_wake_tick - g_isr_tick));
            CHECK("ISR wakes thread within 5ms",
                  g_wake_tick >= g_isr_tick && (g_wake_tick - g_isr_tick) <= 5U);
            (void)mini_os_timer_delete(t);
            (void)mini_os_thread_delete(w);
        }
    }
}
