/* phase 09: timeslice_deadline_pool_tests */
#include "fixtures.h"

void t09_run(void)
{
    MT_LOG_INFO("st", "==== timeslice / deadline / memory pool ====");

    /* T1. 时间片读写 + 同优先级忙等任务轮转 */
    {
        mini_os_thread_t *a;
        mini_os_thread_t *b;
        mini_os_tick_t    ts = 0;

        g_ts_a = 0;
        g_ts_b = 0;
        a = mini_os_thread_create("tsa", 448U, 5U, ts_busy_worker, (void *)&g_ts_a);
        b = mini_os_thread_create("tsb", 448U, 5U, ts_busy_worker, (void *)&g_ts_b);
        CHECK("timeslice: threads created", a != NULL && b != NULL);
        if (a != NULL && b != NULL)
        {
            CHECK("timeslice: set", mini_os_thread_set_timeslice(a, 5U) == 0);
            CHECK("timeslice: get", mini_os_thread_get_timeslice(a, &ts) == 0);
            MT_LOG_INFO("st", "timeslice: stored=%u (expect 5)", (unsigned)ts);
            CHECK("timeslice: value round-trip", ts == 5U);

            (void)mini_os_thread_delay_ms(300U);
            MT_LOG_INFO("st", "timeslice: rr count a=%d b=%d", g_ts_a, g_ts_b);
            CHECK("timeslice: both busy threads ran", g_ts_a > 0 && g_ts_b > 0);
            (void)mini_os_thread_delete(a);
            (void)mini_os_thread_delete(b);
        }
    }

    /* T2. EDF / DEADLINE：设置 deadline + 读统计计数 */
    {
        mini_os_thread_t *t = mini_os_thread_create("dlt", 448U, 6U, ts_busy_worker, (void *)&g_ts_a);
        mini_os_uint32_t  miss = 7, fin = 7, thr = 7;

        CHECK("deadline: thread created", t != NULL);
        if (t != NULL)
        {
            CHECK("deadline: set", mini_os_thread_set_deadline(t, 200U) == 0);
            CHECK("deadline: get miss count", mini_os_thread_get_dl_miss_count(t, &miss) == 0);
            CHECK("deadline: get finish count", mini_os_thread_get_dl_finish_count(t, &fin) == 0);
            CHECK("deadline: get throttle count", mini_os_thread_get_dl_throttle_count(t, &thr) == 0);
            MT_LOG_INFO("st", "deadline: miss=%u finish=%u throttle=%u",
                        miss, fin, thr);
            CHECK("deadline: counters readable", miss == 0U && fin == 0U && thr == 0U);
            (void)mini_os_thread_delete(t);
        }
    }

    /* T3. 低层内存池：init / alloc / free / expand */
    {
        static uint8_t            s_pool[2048] __attribute__((aligned(8)));
        static uint8_t            s_extra[1024] __attribute__((aligned(8)));
        static mini_os_memory_t   s_mp;
        mini_os_memory_config_t   cfg;
        void                     *p1;
        void                     *p2;

        cfg.name       = "mp";
        cfg.static_mem = s_pool;
        cfg.static_len = sizeof(s_pool);

        CHECK("mem pool: init", mini_os_memory_init(&s_mp, &cfg) == 0);
        p1 = mini_os_memory_alloc(&s_mp, 128U);
        CHECK("mem pool: alloc 128", p1 != NULL);
        if (p1 != NULL)
        {
            CHECK("mem pool: free", mini_os_memory_free(&s_mp, p1) == 0);
        }
        CHECK("mem pool: expand", mini_os_memory_expand(&s_mp, s_extra, sizeof(s_extra)) == 0);
        p2 = mini_os_memory_alloc(&s_mp, 1536U);
        MT_LOG_INFO("st", "mem pool: alloc 1536 after expand -> %s", p2 ? "ok" : "fail");
        CHECK("mem pool: expanded space usable", p2 != NULL);
        if (p2 != NULL)
        {
            (void)mini_os_memory_free(&s_mp, p2);
        }
        CHECK("mem pool: deinit", mini_os_memory_deinit(&s_mp) == 0);
    }
}
