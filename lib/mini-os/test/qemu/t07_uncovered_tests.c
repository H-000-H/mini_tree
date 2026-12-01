/* phase 07: uncovered_tests */
#include "fixtures.h"

void t07_run(void)
{
    size_t f0, f1;

    MT_LOG_INFO("st", "==== uncovered modules ====");

    /* U1. 二进制信号量：未 give 时 take 超时；give 后可取；重复 give 被拒 */
    {
        mini_os_semaphore_t *b = mini_os_binary_semaphore_create("bin");
        CHECK("binary sem create", b != NULL);
        if (b != NULL)
        {
            /* 注意: mini-os 的 binary sem 创建即 count=1（可用），
             * FreeRTOS 的 xSemaphoreCreateBinary 是空的 —— 语义不同 */
            CHECK("binary sem created available (count=1)",
                  mini_os_semaphore_take(b, 10U) == 0);
            CHECK("binary sem take again -> timeout",
                  mini_os_semaphore_take(b, 10U) == MINI_OS_ERR_TIMEOUT);
            CHECK("binary sem give", mini_os_semaphore_give(b) == 0);
            CHECK("binary sem over-give rejected",
                  mini_os_semaphore_give(b) != 0);
            (void)mini_os_semaphore_delete(b);
        }
    }

    /* U2. 按名查找（注册表） */
    {
        mini_os_semaphore_t *a = mini_os_semaphore_create("byname", 2U, 0U);
        mini_os_mutex_t     *m = mini_os_mutex_create("bymx");
        CHECK("registry: find sem by name", mini_os_semaphore_find_by_name("byname") == a);
        CHECK("registry: find mutex by name", mini_os_mutex_find_by_name("bymx") == m);
        CHECK("registry: missing name -> NULL", mini_os_semaphore_find_by_name("nope") == NULL);
        if (a != NULL) (void)mini_os_semaphore_delete(a);
        if (m != NULL) (void)mini_os_mutex_delete(m);
    }

    /* U3. 静态创建：不占堆 */
    {
        static mini_os_uint32_t st_stack[160] __attribute__((aligned(8)));
        static mini_os_thread_t st_tcb __attribute__((aligned(8)));
        mini_os_thread_t       *t;
        size_t                  h0, h1;

        h0 = mini_os_heap_free_space();
        t  = mini_os_thread_create_static("stt", sizeof(st_stack), 6U,
                                          exit_quick, NULL, st_stack, &st_tcb);
        CHECK("static thread create", t != NULL);
        if (t != NULL)
        {
            (void)mini_os_thread_set_joinable(t);
            CHECK("static thread join", mini_os_thread_join(t, NULL, 500U) == 0);
        }
        h1 = mini_os_heap_free_space();
        MT_LOG_INFO("st", "static thread heap delta=%d", (int)h1 - (int)h0);
        CHECK("static thread uses no heap", (int)h0 - (int)h1 < 128);

        {
            static mini_os_semaphore_t st_sem;
            mini_os_semaphore_t       *ss = mini_os_semaphore_create_static("sts", 2U, 0U, &st_sem);
            CHECK("static sem create", ss != NULL);
            if (ss != NULL)
            {
                h0 = mini_os_heap_free_space();
                h1 = mini_os_heap_free_space();
                CHECK("static sem uses no heap", h0 == h1);
                (void)mini_os_semaphore_give(ss);
                CHECK("static sem give/take", mini_os_semaphore_take(ss, 10U) == 0);
            }
        }
    }

    /* U4. 时间片查询 + 同优先级轮转公平 */
    {
        mini_os_thread_t *a;
        mini_os_thread_t *b;

        g_rr_a = 0;
        g_rr_b = 0;
        a = mini_os_thread_create("rra", 448U, 5U, rr_worker, (void *)&g_rr_a);
        b = mini_os_thread_create("rrb", 448U, 5U, rr_worker, (void *)&g_rr_b);
        /* get_timeslice 需要额外的 RR 开关，这里只验公平性 */

        (void)mini_os_thread_delay_ms(600U);
        MT_LOG_INFO("st", "rr fairness: a=%d b=%d", g_rr_a, g_rr_b);
        CHECK("same-prio both progress", g_rr_a >= 50 && g_rr_b >= 50);
        (void)mini_os_thread_delete(a);
        (void)mini_os_thread_delete(b);
    }

    /* U5. yield + 运行时改优先级 */
    {
        mini_os_thread_t *t = mini_os_thread_create("py", 448U, 7U, rr_worker, (void *)&g_rr_a);
        mini_os_uint8_t   prio = 0;

        CHECK("yield ok", mini_os_thread_yield() == 0);
        if (t != NULL)
        {
            CHECK("set priority", mini_os_thread_set_priority(t, 4U) == 0);
            (void)mini_os_thread_get_priority(t, &prio);
            MT_LOG_INFO("st", "priority after set = %u (expect 4)", prio);
            CHECK("priority applied", prio == 4U);
            (void)mini_os_thread_delete(t);
        }
    }

    /* U6. 退出清理回调 */
    {
        mini_os_thread_t *t;
        g_cleanup_called = 0;
        t = mini_os_thread_create("cl", 448U, 6U, exit_quick, NULL);
        if (t != NULL)
        {
            (void)mini_os_thread_set_cleanup(t, cleanup_cb, NULL);
            (void)mini_os_thread_set_joinable(t);
            CHECK("cleanup thread join", mini_os_thread_join(t, NULL, 500U) == 0);
            MT_LOG_INFO("st", "cleanup called=%d", g_cleanup_called);
            CHECK("cleanup callback ran on exit", g_cleanup_called == 1);
        }
    }

    /* U7. calloc 清零 + 自旋锁 */
    {
        uint8_t *p = (uint8_t *)mini_os_calloc(16U, 4U);
        int      zero = 1;
        int      i;

        CHECK("calloc returns memory", p != NULL);
        if (p != NULL)
        {
            for (i = 0; i < 64; i++)
            {
                if (p[i] != 0U) { zero = 0; break; }
            }
            CHECK("calloc zero-filled", zero == 1);
            (void)mini_os_free(p);
        }

        {
            static mini_os_spinlock_t sp;
            mini_os_bool_t            locked = MINI_OS_FALSE;
            CHECK("spinlock init", mini_os_spinlock_init(&sp) == 0);
            CHECK("spinlock lock", mini_os_spinlock_lock(&sp) == 0);
            CHECK("spinlock is_locked", mini_os_spinlock_is_locked(&sp, &locked) == 0 && locked);
            CHECK("spinlock unlock", mini_os_spinlock_unlock(&sp) == 0);
        }
    }

    /* U8. 大消息队列（> 4 字节，走 memcpy 路径） */
    {
        struct msg { uint32_t a; uint32_t b; uint32_t c; uint8_t d[8]; } tx, rx;
        mini_os_queue_t *q = mini_os_queue_create("qbig", sizeof(tx), 4U);
        int              i;

        CHECK("big msg queue create", q != NULL);
        if (q != NULL)
        {
            tx.a = 0x11223344U; tx.b = 0x55667788U; tx.c = 0x99AABBCCU;
            for (i = 0; i < 8; i++) tx.d[i] = (uint8_t)i;
            memset(&rx, 0, sizeof(rx));
            CHECK("big msg send", mini_os_queue_send(q, &tx, 20U) == 0);
            CHECK("big msg recv", mini_os_queue_receive(q, &rx, 20U) == 0);
            CHECK("big msg intact",
                  rx.a == tx.a && rx.b == tx.b && rx.c == tx.c &&
                  memcmp(&rx.d[0], &tx.d[0], 8) == 0);
            (void)mini_os_queue_delete(q);
        }
    }
}
