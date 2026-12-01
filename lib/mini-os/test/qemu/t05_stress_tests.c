/* phase 05: stress_tests */
#include "fixtures.h"

void t05_run(void)
{
    mini_os_thread_t *th[ST_N];
    size_t            free0 = 0;
    size_t            free1 = 0;
    int               i;

    MT_LOG_INFO("st", "==== stress begin ====");
    free0 = mini_os_heap_free_space();

    g_st_q     = mini_os_queue_create("stq", sizeof(uint32_t), 8U);
    g_st_mx    = mini_os_mutex_create("stm");
    g_st_sem   = mini_os_semaphore_create("sts", ST_N * 4U, 0U);
    CHECK("stress: objects created", g_st_q && g_st_mx && g_st_sem);

    for (i = 0; i < ST_N; i++)
    {
        th[i] = mini_os_thread_create("stw", 512U, 5U, stress_worker, (void *)(intptr_t)i);
        CHECK("stress: worker created", th[i] != NULL);
    }

    /* 等所有 worker 跑完，最多 8 秒 */
    for (i = 0; i < 800 && g_st_done < ST_N; i++)
    {
        (void)mini_os_thread_delay_ms(10U);
    }

    MT_LOG_INFO("st", "stress: sem=%u q_ok=%u q_fail=%u mutex=%u alloc=%u evt=%u done=%d",
                g_st_sem_ok, g_st_q_ok, g_st_q_fail, g_st_mx_ok, g_st_alloc_ok,
                g_st_evt_ok, g_st_done);
    CHECK("stress: all workers finished", g_st_done == ST_N);
    CHECK("stress: sem operations", g_st_sem_ok > 0U);
    CHECK("stress: queue operations", (g_st_q_ok + g_st_q_fail) > 0U);
    CHECK("stress: mutex operations", g_st_mx_ok > 0U);
    CHECK("stress: alloc operations", g_st_alloc_ok > 0U);

    for (i = 0; i < ST_N; i++)
    {
        (void)mini_os_thread_delete(th[i]);
    }

    /* 线程 churn：100 次 create + join */
    {
        int ok = 0;
        g_churn_cnt = 0;
        for (i = 0; i < 100; i++)
        {
            mini_os_thread_t *t = mini_os_thread_create("ch", 320U, 6U, churn_worker, NULL);
            if (t == NULL)
            {
                break;
            }
            (void)mini_os_thread_set_joinable(t);
            if (mini_os_thread_join(t, NULL, 500U) == 0)
            {
                ok++;
            }
        }
        MT_LOG_INFO("st", "churn: %d/100 create+join ok, ran=%u", ok, g_churn_cnt);
        CHECK("churn: 100 create+join", ok == 100);
        CHECK("churn: every thread ran", g_churn_cnt == 100U);
    }

    /* 定时器 churn：50 次 create/start/stop/delete */
    {
        int t_ok = 0;
        for (i = 0; i < 50; i++)
        {
            mini_os_timer_t *t = mini_os_timer_create("tc", periodic_cb, NULL, 10U,
                                                      MINI_OS_TIMER_FLAG_ONE_SHOT,
                                                      MINI_OS_TIMER_FLAG_HARD);
            if (t == NULL)
            {
                break;
            }
            if (mini_os_timer_start(t) == 0)
            {
                (void)mini_os_timer_stop(t);
                t_ok++;
            }
            (void)mini_os_timer_delete(t);
        }
        MT_LOG_INFO("st", "timer churn: %d/50 ok", t_ok);
        CHECK("timer churn no leak", t_ok == 50);
    }

    (void)mini_os_thread_delay_ms(300U);   /* join 的尸体由 idle 收，给一轮时间 */
    free1 = mini_os_heap_free_space();
    MT_LOG_INFO("st", "heap free: before=%u after=%u delta=%d",
                (unsigned)free0, (unsigned)free1, (int)free1 - (int)free0);
    CHECK("stress: no heap leak (delta < 1KB)",
          (int)free0 - (int)free1 < 1024);
}
