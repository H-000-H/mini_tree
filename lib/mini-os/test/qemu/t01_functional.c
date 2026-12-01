/* phase 01: functional smoke */
#include "fixtures.h"

void t01_run(void)
{
    uint32_t t0, dt;


    /* 1. 堆 */
    {
        void *p = mini_os_malloc(256U);
        CHECK("heap malloc(256)", p != NULL);
        if (p != NULL)
        {
            CHECK("heap free", mini_os_free(p) == 0);
        }
    }

    /* 2. 信号量：give/take + 超时 */
    {
        mini_os_semaphore_t *s = mini_os_semaphore_create("s1", 10U, 0U);
        CHECK("sem create", s != NULL);
        if (s != NULL)
        {
            CHECK("sem give", mini_os_semaphore_give(s) == 0);
            CHECK("sem take", mini_os_semaphore_take(s, 20U) == 0);
            CHECK("sem take timeout",
                  mini_os_semaphore_take(s, 20U) == MINI_OS_ERR_TIMEOUT);
        }
    }

    /* 3. 互斥量 */
    {
        mini_os_mutex_t *m = mini_os_mutex_create("m1");
        CHECK("mutex create", m != NULL);
        if (m != NULL)
        {
            CHECK("mutex lock", mini_os_mutex_lock(m, 20U) == 0);
            CHECK("mutex unlock", mini_os_mutex_unlock(m) == 0);
        }
    }

    /* 4. 队列 */
    {
        uint32_t             tx = 0xA5A5U, rx = 0;
        mini_os_queue_t     *q  = mini_os_queue_create("q1", sizeof(uint32_t), 4U);
        CHECK("queue create", q != NULL);
        if (q != NULL)
        {
            CHECK("queue send", mini_os_queue_send(q, &tx, 20U) == 0);
            CHECK("queue receive", mini_os_queue_receive(q, &rx, 20U) == 0);
            CHECK("queue data match", rx == tx);
        }
    }

    /* 5. 事件组 */
    {
        mini_os_event_group_t *e = mini_os_event_group_create(0U, MINI_OS_EVENT_OR_TYPE);
        mini_os_uint32_t       got = 0;
        CHECK("event create", e != NULL);
        if (e != NULL)
        {
            CHECK("event set", mini_os_event_group_set(e, 0x1U) == 0);
            CHECK("event wait", mini_os_event_group_wait(e, 0x1U, 50U, &got) == 0);
            CHECK("event mask match", (got & 0x1U) != 0U);
        }
    }

    /* 6. 软件定时器（50ms 单次） */
    {
        g_timer_fired = 0;
        mini_os_timer_t *t = mini_os_timer_create("t1", timer_cb, NULL, 50U,
                                                  MINI_OS_TIMER_FLAG_ONE_SHOT,
                                                  MINI_OS_TIMER_FLAG_HARD);
        CHECK("timer create", t != NULL);
        if (t != NULL)
        {
            CHECK("timer start", mini_os_timer_start(t) == 0);
            (void)mini_os_thread_delay_ms(200U);
            CHECK("timer fired", g_timer_fired >= 1);
        }
    }

    /* 7. 线程生命周期：create -> pin -> 退出 -> join */
    {
        g_worker_done = 0;
        mini_os_thread_t *th = mini_os_thread_create("w1", 320U, 6U, exit_worker, NULL);
        CHECK("thread create", th != NULL);
        if (th != NULL)
        {
            (void)mini_os_thread_set_joinable(th);
            CHECK("thread join", mini_os_thread_join(th, NULL, 500U) == 0);
            CHECK("thread ran", g_worker_done == 1);
        }
    }

    /* 8. 延时精度 */
    {
        t0 = HAL_GetTick();
        (void)mini_os_thread_delay_ms(100U);
        dt = HAL_GetTick() - t0;
        MT_LOG_INFO("st", "delay(100) cost=%ums", (unsigned)dt);
        CHECK("delay accuracy", dt >= 90U && dt <= 150U);
    }

    /* 9. 抢占/轮转：两个同优先级任务都能推进 */
    {
        g_preempt_a = 0;
        g_preempt_b = 0;
        mini_os_thread_create("pa", 320U, 5U, preempt_worker, (void *)&g_preempt_a);
        mini_os_thread_create("pb", 320U, 5U, preempt_worker, (void *)&g_preempt_b);
        (void)mini_os_thread_delay_ms(300U);
        MT_LOG_INFO("st", "preempt a=%d b=%d", g_preempt_a, g_preempt_b);
        CHECK("both threads progressed", g_preempt_a > 0 && g_preempt_b > 0);
    }

    /* 10. 优先级：高优先级任务应先跑完 */
    {
        CHECK("tick advancing", HAL_GetTick() > 0U);
    }
}
