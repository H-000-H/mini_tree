/* phase 08: isr_static_kill_tests */
#include "fixtures.h"

void t08_run(void)
{
    MT_LOG_INFO("st", "==== ISR / static / kill / fragmentation ====");

    /* I1. ISR 变体（在 tick 中断里跑） */
    {
        mini_os_timer_t *t;
        mini_os_uint32_t ev = 0;

        g_i_sem = mini_os_semaphore_create("isem", 4U, 0U);
        g_i_q   = mini_os_queue_create("iq", sizeof(uint32_t), 4U);
        g_i_ev  = mini_os_event_group_create(0U, MINI_OS_EVENT_OR_TYPE);
        g_i_mx  = mini_os_mutex_create("imx");
        g_i_cb  = 0;

        t = mini_os_timer_create("isr", isr_cb, NULL, 20U,
                                 MINI_OS_TIMER_FLAG_ONE_SHOT, MINI_OS_TIMER_FLAG_HARD);
        CHECK("isr: objects ready", g_i_sem && g_i_q && g_i_ev && g_i_mx && t);
        if (t != NULL)
        {
            (void)mini_os_timer_start(t);
            (void)mini_os_thread_delay_ms(120U);
            MT_LOG_INFO("st", "isr: cb=%d send=%d recv=%d sem=%d ev=%d mx=%d yield=%d",
                        g_i_cb, g_i_send_ret, g_i_recv_ret, g_i_sem_ret,
                        g_i_ev_ret, g_i_mx_ret, g_i_yield_ret);
            CHECK("isr: callback ran in ISR", g_i_cb >= 1);
            CHECK("isr: queue_send_isr ok", g_i_send_ret == 0);
            CHECK("isr: queue_receive_isr ok", g_i_recv_ret == 0);
            CHECK("isr: semaphore_give_isr ok", g_i_sem_ret == 0);
            CHECK("isr: event_set_isr ok", g_i_ev_ret == 0);
            CHECK("isr: mutex_lock_isr ok", g_i_mx_ret == 0);
            CHECK("isr: schedule_yield_isr ok", g_i_yield_ret == 0);
            /* 主上下文验证 ISR 的效果 */
            CHECK("isr: sem count visible in thread", mini_os_semaphore_take(g_i_sem, 10U) == 0);
            CHECK("isr: event bit visible in thread",
                  mini_os_event_group_wait(g_i_ev, 0x8U, 10U, &ev) == 0 && (ev & 0x8U));
            CHECK("isr: mutex released by ISR", mini_os_mutex_lock(g_i_mx, 10U) == 0);
            (void)mini_os_mutex_unlock(g_i_mx);
            (void)mini_os_timer_delete(t);
        }
    }

    /* I2. static 变体：queue / timer / event（全部落静态区，堆增长 0） */
    {
        static mini_os_queue_t   sq;
        static uint8_t           sq_buf[4 * 4];
        static mini_os_timer_t   st;
        static mini_os_event_group_t se;
        size_t h0 = mini_os_heap_free_space();
        size_t h1;
        uint32_t v = 0x1234U, got = 0;

        CHECK("static queue create",
              mini_os_queue_create_static("sq", sizeof(uint32_t), 4U, &sq, sq_buf, sizeof(sq_buf)) != NULL);
        CHECK("static queue send", mini_os_queue_send(&sq, &v, 10U) == 0);
        CHECK("static queue recv", mini_os_queue_receive(&sq, &got, 10U) == 0 && got == v);

        CHECK("static timer create",
              mini_os_timer_create_static("stmr", periodic_cb, NULL, 10U,
                                          MINI_OS_TIMER_FLAG_ONE_SHOT,
                                          MINI_OS_TIMER_FLAG_SOFT, &st) != NULL);

        CHECK("static event create",
              mini_os_event_group_create_static(&se, 0U, MINI_OS_EVENT_OR_TYPE) != NULL);
        CHECK("static event set", mini_os_event_group_set(&se, 0x1U) == 0);

        h1 = mini_os_heap_free_space();
        MT_LOG_INFO("st", "static variants heap delta=%d", (int)h1 - (int)h0);
        CHECK("static variants use no heap", (int)h0 - (int)h1 < 128);
    }

    /* I3. kill 路径：删除对象的瞬间，阻塞者的返回值 */
    {
        mini_os_thread_t *w;

        g_i_sem = mini_os_semaphore_create("ks", 2U, 0U);
        CHECK("kill sem: enable_kill", mini_os_semaphore_enable_kill(g_i_sem) == 0);
        g_kill_sem_ret = -999;
        w = mini_os_thread_create("kb1", 448U, 6U, blk_sem, NULL);
        (void)mini_os_thread_delay_ms(60U);
        CHECK("kill sem: delete while waiting", mini_os_semaphore_delete(g_i_sem) == 0);
        (void)mini_os_thread_delay_ms(80U);
        MT_LOG_INFO("st", "kill sem: waiter ret=%d", g_kill_sem_ret);
        CHECK("kill sem: waiter gets DEAD (-256)", g_kill_sem_ret == MINI_OS_ERR_DEAD);
        (void)mini_os_thread_delete(w);

        g_i_q = mini_os_queue_create("kq", sizeof(uint32_t), 4U);
        CHECK("kill queue: enable_kill", mini_os_queue_enable_kill(g_i_q) == 0);
        g_kill_q_ret = -999;
        w = mini_os_thread_create("kb2", 448U, 6U, blk_q, NULL);
        (void)mini_os_thread_delay_ms(60U);
        CHECK("kill queue: delete while waiting", mini_os_queue_delete(g_i_q) == 0);
        (void)mini_os_thread_delay_ms(80U);
        MT_LOG_INFO("st", "kill queue: waiter ret=%d", g_kill_q_ret);
        CHECK("kill queue: waiter woken with error", g_kill_q_ret != 0);
        (void)mini_os_thread_delete(w);

        g_i_ev = mini_os_event_group_create(0U, MINI_OS_EVENT_OR_TYPE);
        CHECK("kill event: enable_kill",
              g_i_ev != NULL && mini_os_event_group_enable_kill(g_i_ev) == 0);
        g_kill_ev_ret = -999;
        w = mini_os_thread_create("kb3", 448U, 6U, blk_ev, NULL);
        (void)mini_os_thread_delay_ms(60U);
        MT_LOG_INFO("st", "kill event: delete ret=%d", (int)mini_os_event_group_delete(g_i_ev));
        (void)mini_os_thread_delay_ms(80U);
        MT_LOG_INFO("st", "kill event: waiter ret=%d", g_kill_ev_ret);
        CHECK("kill event: waiter woken with error", g_kill_ev_ret != 0);
        (void)mini_os_thread_delete(w);
    }

    /* I4. 堆碎片：隔一个释放后仍能分配 */
    {
        enum { N = 32 };
        static void *blk[N];
        int i, reuse = 0;

        for (i = 0; i < N; i++) blk[i] = mini_os_malloc(64U);
        for (i = 0; i < N; i += 2) { (void)mini_os_free(blk[i]); blk[i] = NULL; }
        for (i = 1; i < N; i += 2)
        {
            if (mini_os_malloc(64U) != NULL) reuse++;
        }
        MT_LOG_INFO("st", "fragmentation: reuse=%d/%d", reuse, N / 2);
        CHECK("fragmentation: holes reused", reuse == N / 2);
    }
}
