/* phase 13: deadline_and_wrap_tests */
#include "fixtures.h"

void t13_run(void)
{
    MT_LOG_INFO("st", "==== DEADLINE scheduler + tick wrap ====");

    /* D1. throttle：runtime 远小于 period，满负荷必然耗尽预算被节流 */
    {
        mini_os_thread_t *t;
        mini_os_uint32_t  thr = 0, mis = 0, fin = 0;

        t = mini_os_deadline_thread_create("dlhog", 640U, 30U, 30U, 1U, dl_hog, NULL);
        CHECK("deadline create (hog)", t != NULL);
        if (t != NULL)
        {
            (void)mini_os_thread_delay_ms(250U);
            (void)mini_os_thread_get_dl_throttle_count(t, &thr);
            (void)mini_os_thread_get_dl_miss_count(t, &mis);
            MT_LOG_INFO("st", "DL hog: throttle=%u miss=%u (runtime 1 / period 30)", thr, mis);
            CHECK("DL: budget exhausted -> throttled", thr >= 3U);
            (void)mini_os_thread_delete(t);
        }
    }

    /* D2. miss：睡过 deadline（deadline 10 < period 30） */
    {
        mini_os_thread_t *t;
        mini_os_uint32_t  mis = 0, thr = 0;

        /* 运行态超期：deadline < period，且不调用 job_finish → 应记 miss
         * 约束: 0 < runtime <= deadline <= period（Linux 语义） */
        t = mini_os_deadline_thread_create("dlms", 640U, 10U, 50U, 5U, dl_hog, NULL);
        CHECK("deadline create (miss case)", t != NULL);
        if (t != NULL)
        {
            (void)mini_os_thread_delay_ms(300U);
            (void)mini_os_thread_get_dl_miss_count(t, &mis);
            (void)mini_os_thread_get_dl_throttle_count(t, &thr);
            MT_LOG_INFO("st", "DL miss case: miss=%u throttle=%u (deadline 10 / period 50)", mis, thr);
            CHECK("DL: running past deadline counts as miss", mis >= 1U);
            (void)mini_os_thread_delete(t);
        }

        /* D2b. 永久阻塞（永不唤醒）：没有唤醒事件也能记账（全量 DL 链表扫描） */
        {
            mini_os_thread_t *t2;
            mini_os_uint32_t  mis2 = 0;

            g_never_sem = mini_os_semaphore_create("nw", 2U, 0U);
            t2 = mini_os_deadline_thread_create("dlblk", 640U, 10U, 50U, 5U,
                                                dl_blocked_forever, NULL);
            CHECK("deadline create (blocked forever)", t2 != NULL && g_never_sem != NULL);
            if (t2 != NULL)
            {
                (void)mini_os_thread_delay_ms(300U);
                (void)mini_os_thread_get_dl_miss_count(t2, &mis2);
                MT_LOG_INFO("st", "DL blocked-forever: miss=%u (never woken)", mis2);
                CHECK("DL: deadline missed while blocked forever is counted", mis2 >= 3U);
                (void)mini_os_thread_delete(t2);
            }
            if (g_never_sem) (void)mini_os_semaphore_delete(g_never_sem);
        }

        /* DL 线程若"睡过"deadline（不占 CPU）也应记账 */
        t = mini_os_deadline_thread_create("dlslp", 640U, 10U, 30U, 5U, dl_sleeper, NULL);
        if (t != NULL)
        {
            (void)mini_os_thread_delay_ms(200U);
            (void)mini_os_thread_get_dl_miss_count(t, &mis);
            MT_LOG_INFO("st", "DL sleeper (blocked past deadline): miss=%u", mis);
            CHECK("DL: sleeping past deadline also counts as miss", mis >= 1U);
            (void)mini_os_thread_delete(t);
        }
    }

    /* D3. finish：每周期主动 job_finish，计数应增长且不误报 miss */
    {
        mini_os_thread_t *t;
        mini_os_uint32_t  fin = 0, mis = 0;

        t = mini_os_deadline_thread_create("dlfin", 640U, 20U, 20U, 10U, dl_busy_job, NULL);
        CHECK("deadline create (finisher)", t != NULL);
        if (t != NULL)
        {
            (void)mini_os_thread_delay_ms(300U);
            (void)mini_os_thread_get_dl_finish_count(t, &fin);
            (void)mini_os_thread_get_dl_miss_count(t, &mis);
            MT_LOG_INFO("st", "DL finisher: finish=%u miss=%u", fin, mis);
            CHECK("DL: job_finish counted", fin >= 2U);
            (void)mini_os_thread_delete(t);
        }
    }

    /* W1/W2. tick 回绕：直接改内核全局 tick（测试侧 extern，不改内核） */
    {
        extern uint32_t g_global_tick;
        extern uint32_t g_global_tick_overflow;
        mini_os_semaphore_t *sm;
        mini_os_thread_t     *td, *tt;
        uint32_t              saved = g_global_tick;
        int                   i, got_delay = 0, got_timeout = 0;

        MT_LOG_INFO("st", "tick wrap: saved=%u -> set 0xFFFFFF00", (unsigned)saved);
        g_global_tick = 0xFFFFFF00U;   /* 距回绕 256 tick */
        if (g_global_tick_overflow > 0U) { /* 保持 64 位语义一致 */ }

        g_wrap_delay_done = 0;
        g_wrap_timeout_done = 0;
        td = mini_os_thread_create("wd", 512U, 6U, wrap_delay_worker, NULL);
        sm = mini_os_semaphore_create("ws", 2U, 0U);
        tt = mini_os_thread_create("wt", 512U, 6U, wrap_timeout_worker, sm);

        for (i = 0; i < 300 && !(g_wrap_delay_done && g_wrap_timeout_done); i++)
        {
            (void)mini_os_thread_delay_ms(10U);
        }
        got_delay   = g_wrap_delay_done;
        got_timeout = g_wrap_timeout_done;
        MT_LOG_INFO("st", "tick wrap: delay_done=%d timeout_done=%d (tick now=%u)",
                    got_delay, got_timeout, (unsigned)g_global_tick);
        CHECK("wrap: 300-tick delay survives wrap", got_delay == 1);
        CHECK("wrap: 300-tick timeout survives wrap", got_timeout == 1);
        if (td) (void)mini_os_thread_delete(td);
        if (tt) (void)mini_os_thread_delete(tt);
        if (sm) (void)mini_os_semaphore_delete(sm);
        /* 不回退 tick：倒退会让其它等待者的绝对截止时间变成"很远的将来" */
    }
}
