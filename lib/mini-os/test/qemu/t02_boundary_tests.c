/* phase 02: boundary_tests */
#include "fixtures.h"

void t02_run(void)
{
    int i;

    /* B1. 堆耗尽：一直 malloc 到失败，记录上限，再全释放 */
    {
        enum { MAX_BLK = 2048 };
        static void *blk[MAX_BLK];   /* 16KB 不能放栈上 */
        int   n = 0;

        while (n < MAX_BLK)
        {
            blk[n] = mini_os_malloc(256U);
            if (blk[n] == NULL)
            {
                break;
            }
            n++;
            if ((n % 200) == 0)
            {
                MT_LOG_INFO("st", "heap: allocated %d blocks", n);
            }
        }
        MT_LOG_INFO("st", "heap: %d x 256B blocks before exhaustion", n);
        CHECK("heap exhaustion returns NULL", n < MAX_BLK);
        for (i = 0; i < n; i++)
        {
            (void)mini_os_free(blk[i]);
        }
        {
            void *again = mini_os_malloc(256U);
            CHECK("heap recovers after free", again != NULL);
            (void)mini_os_free(again);
        }
    }

    /* B2. 队列满 / 空 */
    {
        uint32_t         v = 1;
        mini_os_queue_t *q = mini_os_queue_create("qb", sizeof(uint32_t), 4U);
        if (q != NULL)
        {
            int sent = 0;
            while (sent < 4 && mini_os_queue_send(q, &v, 0U) == 0)
            {
                sent++;
            }
            CHECK("queue full rejects", mini_os_queue_send(q, &v, 5U) == MINI_OS_ERR_TIMEOUT);
            while (mini_os_queue_receive(q, &v, 0U) == 0)
            {
            }
            CHECK("queue empty rejects",
                  mini_os_queue_receive(q, &v, 5U) == MINI_OS_ERR_TIMEOUT);
        }
    }

    /* B3. 信号量计数上限 */
    {
        mini_os_semaphore_t *sm = mini_os_semaphore_create("sb", 2U, 0U);
        if (sm != NULL)
        {
            (void)mini_os_semaphore_give(sm);
            (void)mini_os_semaphore_give(sm);
            mini_os_err_t over = mini_os_semaphore_give(sm);
            MT_LOG_INFO("st", "sem over-give ret=%d", (int)over);
            CHECK("sem max_count enforced", over != 0);
        }
    }

    /* B4. 普通互斥量不可重入；递归互斥量可重入 */
    {
        mini_os_mutex_t *m  = mini_os_mutex_create("mb");
        mini_os_mutex_t *rm = mini_os_mutex_recursive_create("rb");
        if (m != NULL)
        {
            (void)mini_os_mutex_lock(m, 10U);
            CHECK("mutex not reentrant", mini_os_mutex_lock(m, 10U) != 0);
            (void)mini_os_mutex_unlock(m);
        }
        if (rm != NULL)
        {
            CHECK("recursive lock #1", mini_os_mutex_lock(rm, 10U) == 0);
            CHECK("recursive lock #2", mini_os_mutex_lock(rm, 10U) == 0);
            (void)mini_os_mutex_unlock(rm);
            (void)mini_os_mutex_unlock(rm);
        }
    }

    /* B5. 事件组等待超时（不 set 直接等） */
    {
        mini_os_event_group_t *e = mini_os_event_group_create(0U, MINI_OS_EVENT_WHOLE_TYPE);
        mini_os_uint32_t       got = 0;
        if (e != NULL)
        {
            CHECK("event wait timeout",
                  mini_os_event_group_wait(e, 0x4U, 30U, &got) == MINI_OS_ERR_TIMEOUT);
        }
    }

    /* B6. 周期定时器：300ms 内应触发多次；stop 后停在原值 */
    {
        g_periodic_cnt = 0;
        mini_os_timer_t *t = mini_os_timer_create("tp", periodic_cb, NULL, 100U,
                                                  MINI_OS_TIMER_FLAG_PERIODIC,
                                                  MINI_OS_TIMER_FLAG_HARD);
        if (t != NULL)
        {
            (void)mini_os_timer_start(t);
            (void)mini_os_thread_delay_ms(350U);
            MT_LOG_INFO("st", "periodic fired=%d", g_periodic_cnt);
            CHECK("periodic fires >= 3", g_periodic_cnt >= 3);
            (void)mini_os_timer_stop(t);
            {
                int snap = g_periodic_cnt;
                (void)mini_os_thread_delay_ms(200U);
                CHECK("stop halts timer", g_periodic_cnt == snap);
            }
        }
    }

    /* B7. join 超时：目标还在跑时用短超时 */
    {
        mini_os_thread_t *th = mini_os_thread_create("lw", 320U, 6U, long_worker, NULL);
        if (th != NULL)
        {
            (void)mini_os_thread_set_joinable(th);
            CHECK("join timeout on running thread",
                  mini_os_thread_join(th, NULL, 10U) == MINI_OS_ERR_TIMEOUT);
            CHECK("delete pinned running thread is BUSY",
                  mini_os_thread_delete(th) == MINI_OS_ERR_BUSY);
            CHECK("join after timeout still works",
                  mini_os_thread_join(th, NULL, 4000U) == 0);
        }
    }

    /* B8. 线程数量上限 + 回收后可重建 */
    {
        enum { MAX_TH = 2048 };
        static mini_os_thread_t *tid[MAX_TH];
        int               n = 0;

        while (n < MAX_TH)
        {
            tid[n] = mini_os_thread_create("bt", 320U, 7U, long_worker, NULL);
            if (tid[n] == NULL)
            {
                break;
            }
            n++;
        }
        MT_LOG_INFO("st", "threads created before exhaustion: %d", n);
        CHECK("thread count bounded", n < MAX_TH);
        {
            size_t fa = mini_os_heap_free_space();
            MT_LOG_INFO("st", "heap after creating %d threads = %u", n, (unsigned)fa);
            s_th_before_delete = fa;
        }
        for (i = 0; i < n; i++)
        {
            (void)mini_os_thread_delete(tid[i]);
        }
        {
            size_t fb = mini_os_heap_free_space();
            MT_LOG_INFO("st", "heap after deleting %d threads = %u (delta=%d per-thread=%d)",
                        n, (unsigned)fb,
                        (int)fb - (int)s_th_before_delete,
                        (int)(((long)fb - (long)s_th_before_delete) / (n ? n : 1)));
        }
        CHECK("create again after delete",
              mini_os_thread_create("bt2", 320U, 7U, long_worker, NULL) != NULL);
    }
}
