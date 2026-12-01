/* phase 06: lifecycle_tests */
#include "fixtures.h"

void t06_run(void)
{
    size_t f0, f1;
    int    i;

    MT_LOG_INFO("st", "==== object lifecycle (create/delete x%d) ====", LC_N);

    /* 信号量 */
    f0 = mini_os_heap_free_space();
    for (i = 0; i < LC_N; i++)
    {
        mini_os_semaphore_t *o = mini_os_semaphore_create("lc", 2U, 0U);
        if (o != NULL) (void)mini_os_semaphore_delete(o);
    }
    f1 = mini_os_heap_free_space();
    MT_LOG_INFO("st", "sem  delta=%d per=%d", (int)f1 - (int)f0,
                (int)(((long)f1 - (long)f0) / LC_N));
    CHECK("sem create/delete no leak", (int)f0 - (int)f1 < 64);

    /* 互斥量 */
    f0 = mini_os_heap_free_space();
    for (i = 0; i < LC_N; i++)
    {
        mini_os_mutex_t *o = mini_os_mutex_create("lc");
        if (o != NULL) (void)mini_os_mutex_delete(o);
    }
    f1 = mini_os_heap_free_space();
    MT_LOG_INFO("st", "mutex delta=%d per=%d", (int)f1 - (int)f0,
                (int)(((long)f1 - (long)f0) / LC_N));
    CHECK("mutex create/delete no leak", (int)f0 - (int)f1 < 64);

    /* 队列 */
    f0 = mini_os_heap_free_space();
    for (i = 0; i < LC_N; i++)
    {
        mini_os_queue_t *o = mini_os_queue_create("lc", sizeof(uint32_t), 4U);
        if (o != NULL) (void)mini_os_queue_delete(o);
    }
    f1 = mini_os_heap_free_space();
    MT_LOG_INFO("st", "queue delta=%d per=%d", (int)f1 - (int)f0,
                (int)(((long)f1 - (long)f0) / LC_N));
    CHECK("queue create/delete no leak", (int)f0 - (int)f1 < 128);

    /* 事件组 */
    f0 = mini_os_heap_free_space();
    for (i = 0; i < LC_N; i++)
    {
        mini_os_event_group_t *o = mini_os_event_group_create(0U, MINI_OS_EVENT_OR_TYPE);
        if (o != NULL) (void)mini_os_event_group_delete(o);
    }
    f1 = mini_os_heap_free_space();
    MT_LOG_INFO("st", "event delta=%d per=%d", (int)f1 - (int)f0,
                (int)(((long)f1 - (long)f0) / LC_N));
    CHECK("event create/delete no leak", (int)f0 - (int)f1 < 64);

    /* 定时器 */
    f0 = mini_os_heap_free_space();
    for (i = 0; i < LC_N; i++)
    {
        mini_os_timer_t *o = mini_os_timer_create("lc", periodic_cb, NULL, 10U,
                                                  MINI_OS_TIMER_FLAG_ONE_SHOT,
                                                  MINI_OS_TIMER_FLAG_HARD);
        if (o != NULL) (void)mini_os_timer_delete(o);
    }
    f1 = mini_os_heap_free_space();
    MT_LOG_INFO("st", "timer delta=%d per=%d", (int)f1 - (int)f0,
                (int)(((long)f1 - (long)f0) / LC_N));
    CHECK("timer create/delete no leak", (int)f0 - (int)f1 < 64);

    /* 线程 */
    f0 = mini_os_heap_free_space();
    for (i = 0; i < LC_N; i++)
    {
        mini_os_thread_t *o = mini_os_thread_create("lc", 320U, 7U, churn_worker, NULL);
        if (o != NULL)
        {
            (void)mini_os_thread_set_joinable(o);
            (void)mini_os_thread_join(o, NULL, 500U);
        }
    }
    f1 = mini_os_heap_free_space();
    MT_LOG_INFO("st", "thread delta(immediate)=%d per=%d", (int)f1 - (int)f0,
                (int)(((long)f1 - (long)f0) / LC_N));
    (void)mini_os_thread_delay_ms(300U);   /* 给 idle reaper 机会 */
    f1 = mini_os_heap_free_space();
    MT_LOG_INFO("st", "thread delta(after idle)=%d per=%d", (int)f1 - (int)f0,
                (int)(((long)f1 - (long)f0) / LC_N));
    CHECK("thread create/join no leak", (int)f0 - (int)f1 < 256);
}
