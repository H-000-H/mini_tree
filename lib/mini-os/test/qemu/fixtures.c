/* Shared fixtures: workers, callbacks and state several phases use. */
#include "fixtures.h"

volatile int g_worker_done;
volatile int g_preempt_a;
volatile int g_preempt_b;
volatile int g_timer_fired;

void timer_cb(void *arg)
{
    (void)arg;
    g_timer_fired++;
}

void exit_worker(void *param)
{
    (void)param;
    (void)mini_os_thread_delay_ms(20U);
    g_worker_done = 1;
}

void preempt_worker(void *param)
{
    volatile int *cnt = (volatile int *)param;
    int i;

    for (i = 0; i < 10; i++)
    {
        (*cnt)++;
        (void)mini_os_thread_delay_ms(10U);
    }
}
volatile int g_periodic_cnt;

void periodic_cb(void *arg)
{
    (void)arg;
    g_periodic_cnt++;
}

void long_worker(void *param)
{
    (void)param;
    (void)mini_os_thread_delay_ms(3000U);
}
size_t s_th_before_delete;
mini_os_mutex_t *g_pi_mx;      /* 优先级继承用 */
volatile int     g_low_locked;
volatile int     g_high_got;
volatile int     g_unlock_ret;
volatile int     g_kill_unlock_ret;

void pi_low(void *param)
{
    (void)param;
    if (mini_os_mutex_lock(g_pi_mx, 1000U) == 0)
    {
        g_low_locked = 1;
        (void)mini_os_thread_delay_ms(200U);   /* 持锁期间被高优先级等待 */
        (void)mini_os_mutex_unlock(g_pi_mx);
    }
    for (;;)
    {
        (void)mini_os_thread_delay_ms(1000U);
    }
}

void pi_high(void *param)
{
    (void)param;
    (void)mini_os_thread_delay_ms(50U);        /* 等 L 先拿到锁 */
    if (mini_os_mutex_lock(g_pi_mx, 2000U) == 0)
    {
        g_high_got = 1;
        (void)mini_os_mutex_unlock(g_pi_mx);
    }
    for (;;)
    {
        (void)mini_os_thread_delay_ms(1000U);
    }
}

void xowner_holder(void *param)
{
    (void)param;
    (void)mini_os_mutex_lock(g_pi_mx, 1000U);
    g_low_locked = 1;
    for (;;)
    {
        (void)mini_os_thread_delay_ms(1000U);
    }
}

void kill_holder(void *param)
{
    (void)param;
    (void)mini_os_mutex_lock(g_pi_mx, 1000U);
    g_low_locked = 1;
    (void)mini_os_thread_delay_ms(150U);
    g_kill_unlock_ret = (int)mini_os_mutex_unlock(g_pi_mx);
    for (;;)
    {
        (void)mini_os_thread_delay_ms(1000U);
    }
}

void del_holder(void *param)
{
    (void)param;
    (void)mini_os_mutex_lock(g_pi_mx, 1000U);
    g_low_locked = 1;
    for (;;)
    {
        (void)mini_os_thread_delay_ms(1000U);
    }
}

void del_waiter(void *param)
{
    (void)param;
    (void)mini_os_thread_delay_ms(30U);
    g_unlock_ret = (int)mini_os_mutex_lock(g_pi_mx, 2000U);   /* 记录等待者结果 */
    for (;;)
    {
        (void)mini_os_thread_delay_ms(1000U);
    }
}
volatile int g_susp_cnt;

void susp_worker(void *param)
{
    (void)param;
    for (;;)
    {
        g_susp_cnt++;
        (void)mini_os_thread_delay_ms(10U);
    }
}

void absolute_delay_test(void)
{
    mini_os_tick_t next;
    uint32_t       t0;
    int            i;

    t0 = HAL_GetTick();
    {
        mini_os_tick_t now = 0;
        (void)mini_os_get_tick(&now);
        next = now;          /* 先对齐，循环里再逐周期加 */
    }

    for (i = 0; i < 5; i++)
    {
        next += 100U;
        (void)mini_os_thread_delay_tick_until(next);
    }

    MT_LOG_INFO("st", "absolute delay 5x100t cost=%ums (ideal 500)", (unsigned)(HAL_GetTick() - t0));
    CHECK("absolute delay no drift", (HAL_GetTick() - t0) <= 560U);
}
mini_os_queue_t   *g_st_q;
mini_os_mutex_t   *g_st_mx;
mini_os_semaphore_t *g_st_sem;
volatile uint32_t  g_st_sem_ok;
volatile uint32_t  g_st_q_ok;
volatile uint32_t  g_st_q_fail;
volatile uint32_t  g_st_mx_ok;
volatile uint32_t  g_st_alloc_ok;
volatile uint32_t  g_st_evt_ok;
volatile int       g_st_done;

void stress_worker(void *param)
{
    int      id = (int)(intptr_t)param;
    int      i;
    uint32_t v;

    for (i = 0; i < ST_ITER; i++)
    {
        /* 信号量 */
        if (mini_os_semaphore_give(g_st_sem) == 0 &&
            mini_os_semaphore_take(g_st_sem, 50U) == 0)
        {
            g_st_sem_ok++;
        }

        /* 队列：6 个线程抢同一条，必然有超时 */
        v = (uint32_t)id * 1000U + (uint32_t)i;
        if (mini_os_queue_send(g_st_q, &v, 20U) == 0)
        {
            uint32_t got = 0;
            if (mini_os_queue_receive(g_st_q, &got, 20U) == 0)
            {
                g_st_q_ok++;
            }
            else
            {
                g_st_q_fail++;
            }
        }
        else
        {
            g_st_q_fail++;
        }

        /* 互斥量 */
        if (mini_os_mutex_lock(g_st_mx, 50U) == 0)
        {
            g_st_mx_ok++;
            (void)mini_os_mutex_unlock(g_st_mx);
        }

        /* 堆：分配/释放 64B */
        {
            void *m = mini_os_malloc(64U);
            if (m != NULL)
            {
                g_st_alloc_ok++;
                (void)mini_os_free(m);
            }
        }

        /* 事件组：自己的组，set 后等 */
        {
            mini_os_event_group_t *e = mini_os_event_group_create(0U, MINI_OS_EVENT_OR_TYPE);
            mini_os_uint32_t       got = 0;
            if (e != NULL)
            {
                (void)mini_os_event_group_set(e, 0x2U);
                if (mini_os_event_group_wait(e, 0x2U, 20U, &got) == 0)
                {
                    g_st_evt_ok++;
                }
                (void)mini_os_event_group_delete(e);
            }
        }

        if ((i % 20) == 0)
        {
            (void)mini_os_thread_delay_ms(1U);
        }
    }

    g_st_done++;
    for (;;)
    {
        (void)mini_os_thread_delay_ms(1000U);
    }
}
volatile uint32_t g_churn_cnt;

void churn_worker(void *param)
{
    (void)param;
    g_churn_cnt++;
}
mini_os_semaphore_t *g_sm_cnt;
volatile uint32_t    g_sm_ok;
volatile uint32_t    g_sm_to;

void sem_stress_worker(void *param)
{
    int i;

    (void)param;
    for (i = 0; i < SM_ROUNDS; i++)
    {
        if (mini_os_semaphore_take(g_sm_cnt, 20U) == 0)
        {
            g_sm_ok++;
            (void)mini_os_semaphore_give(g_sm_cnt);
        }
        else
        {
            g_sm_to++;
        }
    }
    for (;;)
    {
        (void)mini_os_thread_delay_ms(1000U);
    }
}
mini_os_queue_t  *g_qq;
volatile uint32_t g_q_sent[Q_PROD];
volatile uint32_t g_q_recv;
volatile uint32_t g_q_bad;     /* 序号不连续 */
volatile int      g_q_done;

void q_producer(void *param)
{
    int      id = (int)(intptr_t)param;
    uint32_t seq;

    for (seq = 0; seq < Q_PER_PROD; seq++)
    {
        uint32_t msg = ((uint32_t)id << 24) | seq;
        while (mini_os_queue_send(g_qq, &msg, 50U) != 0)
        {
            /* 重试，队列可能满 */
        }
        g_q_sent[id]++;
        if ((seq % 10) == 0)
        {
            (void)mini_os_thread_delay_ms(1U);
        }
    }
    g_q_done++;
    for (;;)
    {
        (void)mini_os_thread_delay_ms(1000U);
    }
}

void q_consumer(void *param)
{
    uint32_t expect[Q_PROD] = { 0, 0 };
    (void)param;

    for (;;)
    {
        uint32_t msg = 0;
        if (mini_os_queue_receive(g_qq, &msg, 200U) == 0)
        {
            uint32_t id  = (msg >> 24) & 0x3U;
            uint32_t seq = msg & 0xFFFFFFU;
            if (id < Q_PROD)
            {
                if (seq != expect[id])
                {
                    g_q_bad++;      /* 乱序或丢包 */
                }
                expect[id] = seq + 1U;
            }
            g_q_recv++;
        }
        else if (g_q_sent[0] + g_q_sent[1] >= Q_PROD * Q_PER_PROD && g_q_recv >= Q_PROD * Q_PER_PROD)
        {
            break;
        }
    }
    g_q_done++;
    for (;;)
    {
        (void)mini_os_thread_delay_ms(1000U);
    }
}
volatile uint32_t g_tmr_hits[TMR_N];

void tmr_cb_idx(void *arg)
{
    int idx = (int)(intptr_t)arg;
    if (idx >= 0 && idx < TMR_N)
    {
        g_tmr_hits[idx]++;
    }
}

void sem_queue_timer_stress(void)
{
    mini_os_thread_t *th[SM_THREADS];
    size_t            f0, f1;
    int               i;

    MT_LOG_INFO("st", "==== sem / queue / timer stress begin ====");

    /* 1) 计数信号量争抢：初始 3，6 线程各 200 轮 take/give */
    g_sm_cnt = mini_os_semaphore_create("smx", SM_THREADS, 3U);
    g_sm_ok  = 0;
    g_sm_to  = 0;
    CHECK("sem stress: created", g_sm_cnt != NULL);
    for (i = 0; i < SM_THREADS; i++)
    {
        th[i] = mini_os_thread_create("smw", 448U, 5U, sem_stress_worker, NULL);
    }
    (void)mini_os_thread_delay_ms(2500U);
    MT_LOG_INFO("st", "sem stress: ok=%u timeout=%u", g_sm_ok, g_sm_to);
    CHECK("sem stress: progress", g_sm_ok > 0U);
    {
        mini_os_uint16_t cnt = 0;
        (void)mini_os_semaphore_get_count(g_sm_cnt, &cnt);
        MT_LOG_INFO("st", "sem stress: final count=%u (max %d)", cnt, SM_THREADS);
        CHECK("sem stress: no count corruption", cnt <= SM_THREADS);
    }
    for (i = 0; i < SM_THREADS; i++)
    {
        (void)mini_os_thread_delete(th[i]);
    }

    /* 2) 队列多生产者/多消费者：2x150 条，校验序号连续无丢包 */
    g_qq    = mini_os_queue_create("qs", sizeof(uint32_t), 8U);
    g_q_recv = 0;
    g_q_bad  = 0;
    g_q_done = 0;
    g_q_sent[0] = 0;
    g_q_sent[1] = 0;
    CHECK("queue stress: created", g_qq != NULL);

    for (i = 0; i < Q_PROD; i++)
    {
        (void)mini_os_thread_create("qpr", 448U, 5U, q_producer, (void *)(intptr_t)i);
    }
    for (i = 0; i < Q_CONS; i++)
    {
        (void)mini_os_thread_create("qcs", 448U, 6U, q_consumer, NULL);
    }

    for (i = 0; i < 600 && g_q_done < (Q_PROD + Q_CONS); i++)
    {
        (void)mini_os_thread_delay_ms(10U);
    }
    MT_LOG_INFO("st", "queue stress: sent=%u recv=%u bad=%u done=%d",
                g_q_sent[0] + g_q_sent[1], g_q_recv, g_q_bad, g_q_done);
    CHECK("queue stress: all sent", g_q_sent[0] + g_q_sent[1] == Q_PROD * Q_PER_PROD);
    CHECK("queue stress: all received", g_q_recv == Q_PROD * Q_PER_PROD);
    CHECK("queue stress: no reorder/loss", g_q_bad == 0U);

    /* 3) 定时器压力：20 个 10ms 周期定时器并发，跑 500ms 后停 */
    f0 = mini_os_heap_free_space();
    {
        mini_os_timer_t *tm[TMR_N];
        int              created = 0;

        for (i = 0; i < TMR_N; i++)
        {
            g_tmr_hits[i] = 0;
            tm[i] = mini_os_timer_create("tm", tmr_cb_idx, (void *)(intptr_t)i, 10U,
                                         MINI_OS_TIMER_FLAG_PERIODIC,
                                         MINI_OS_TIMER_FLAG_HARD);
            if (tm[i] != NULL && mini_os_timer_start(tm[i]) == 0)
            {
                created++;
            }
        }
        MT_LOG_INFO("st", "timer stress: %d/%d started", created, TMR_N);
        CHECK("timer stress: all started", created == TMR_N);

        (void)mini_os_thread_delay_ms(500U);

        {
            int min_hits = 1 << 30;
            int total    = 0;
            for (i = 0; i < TMR_N; i++)
            {
                total += (int)g_tmr_hits[i];
                if ((int)g_tmr_hits[i] < min_hits)
                {
                    min_hits = (int)g_tmr_hits[i];
                }
            }
            MT_LOG_INFO("st", "timer stress: total=%d min_per_timer=%d (expect ~50)", total, min_hits);
            CHECK("timer stress: every timer fired >= 20", min_hits >= 20);
        }

        for (i = 0; i < TMR_N; i++)
        {
            if (tm[i] != NULL)
            {
                (void)mini_os_timer_stop(tm[i]);
                (void)mini_os_timer_delete(tm[i]);
            }
        }

        {
            uint32_t snap[TMR_N];
            int      stopped = 1;
            for (i = 0; i < TMR_N; i++)
            {
                snap[i] = g_tmr_hits[i];
            }
            (void)mini_os_thread_delay_ms(150U);
            for (i = 0; i < TMR_N; i++)
            {
                if (g_tmr_hits[i] != snap[i])
                {
                    stopped = 0;
                }
            }
            CHECK("timer stress: all stopped", stopped == 1);
        }
    }
    f1 = mini_os_heap_free_space();
    MT_LOG_INFO("st", "timer stress: heap delta=%d", (int)f1 - (int)f0);
    CHECK("timer stress: no heap leak", (int)f0 - (int)f1 < 256);
}
volatile int g_cleanup_called;
volatile int g_rr_a;
volatile int g_rr_b;

void cleanup_cb(void *arg)
{
    (void)arg;
    g_cleanup_called++;
}

void exit_quick(void *param)
{
    (void)param;
}

void rr_worker(void *param)
{
    volatile int *cnt = (volatile int *)param;
    int           i;

    for (i = 0; i < 100; i++)
    {
        (*cnt)++;
        (void)mini_os_thread_delay_ms(1U);
    }
    for (;;)
    {
        (void)mini_os_thread_delay_ms(1000U);
    }
}
mini_os_semaphore_t   *g_i_sem;
mini_os_queue_t       *g_i_q;
mini_os_event_group_t *g_i_ev;
mini_os_mutex_t       *g_i_mx;
volatile int g_i_cb;
volatile int g_i_send_ret;
volatile int g_i_recv_ret;
volatile int g_i_sem_ret;
volatile int g_i_ev_ret;
volatile int g_i_mx_ret;
volatile int g_i_yield_ret;

void isr_cb(void *arg)
{
    uint32_t m = 0x5A5A5A5AU;

    (void)arg;
    g_i_send_ret  = (int)mini_os_queue_send_isr(g_i_q, &m);
    g_i_recv_ret  = (int)mini_os_queue_receive_isr(g_i_q, &m);
    g_i_sem_ret   = (int)mini_os_semaphore_give_isr(g_i_sem);
    g_i_ev_ret    = (int)mini_os_event_group_set_isr(g_i_ev, 0x8U);
    g_i_mx_ret    = (int)mini_os_mutex_lock_isr(g_i_mx);
    if (g_i_mx_ret == 0)
    {
        (void)mini_os_mutex_unlock_isr(g_i_mx);
    }
    g_i_yield_ret = (int)mini_os_schedule_yield_isr();
    g_i_cb++;
}
volatile int g_kill_sem_ret;
volatile int g_kill_q_ret;
volatile int g_kill_ev_ret;

void blk_sem(void *p) { (void)p; g_kill_sem_ret = (int)mini_os_semaphore_take(g_i_sem, 3000U); for(;;) (void)mini_os_thread_delay_ms(1000U); }

void blk_q(void *p)   { uint32_t v; (void)p; g_kill_q_ret = (int)mini_os_queue_receive(g_i_q, &v, 3000U); for(;;) (void)mini_os_thread_delay_ms(1000U); }

void blk_ev(void *p)  { mini_os_uint32_t v; (void)p; g_kill_ev_ret = (int)mini_os_event_group_wait(g_i_ev, 0x1U, 3000U, &v); for(;;) (void)mini_os_thread_delay_ms(1000U); }
volatile int g_ts_a;
volatile int g_ts_b;

void ts_busy_worker(void *param)
{
    volatile int *c = (volatile int *)param;
    int           i;

    for (i = 0; i < 100000; i++)
    {
        (*c)++;
    }
    for (;;)
    {
        (void)mini_os_thread_delay_ms(1000U);
    }
}
mini_os_mutex_t *g_c1, *g_c2;
volatile int     g_chain_stage;

void chain_low(void *p)
{
    (void)p;
    (void)mini_os_mutex_lock(g_c1, 1000U);
    g_chain_stage = 1;
    (void)mini_os_thread_delay_ms(250U);
    (void)mini_os_mutex_unlock(g_c1);
    for (;;) (void)mini_os_thread_delay_ms(1000U);
}

void chain_mid(void *p)
{
    (void)p;
    (void)mini_os_mutex_lock(g_c2, 1000U);
    (void)mini_os_thread_delay_ms(30U);
    (void)mini_os_mutex_lock(g_c1, 1000U);   /* 阻塞在 L 持有的锁上 */
    (void)mini_os_mutex_unlock(g_c1);
    (void)mini_os_mutex_unlock(g_c2);
    for (;;) (void)mini_os_thread_delay_ms(1000U);
}

void chain_high(void *p)
{
    (void)p;
    (void)mini_os_thread_delay_ms(60U);
    (void)mini_os_mutex_lock(g_c2, 1000U);   /* 阻塞在 M 持有的锁上 */
    (void)mini_os_mutex_unlock(g_c2);
    for (;;) (void)mini_os_thread_delay_ms(1000U);
}
mini_os_semaphore_t *g_wk_sem;
volatile uint32_t    g_isr_tick;
volatile uint32_t    g_wake_tick;

void wake_isr(void *arg)
{
    (void)arg;
    g_isr_tick = HAL_GetTick();
    (void)mini_os_semaphore_give_isr(g_wk_sem);
}

void wake_waiter(void *p)
{
    (void)p;
    for (;;)
    {
        if (mini_os_semaphore_take(g_wk_sem, 1000U) == 0)
        {
            g_wake_tick = HAL_GetTick();
        }
    }
}
volatile uint32_t g_abuse_ok;
volatile uint32_t g_abuse_bad;
mini_os_semaphore_t *g_ab_sem;

void sem_spammer(void *p)
{
    int i;
    (void)p;
    for (i = 0; i < 100; i++)
    {
        if (mini_os_semaphore_give(g_ab_sem) == 0) g_abuse_ok++;
        else g_abuse_bad++;
    }
}
mini_os_mutex_t *g_ab_mx;
volatile int     g_ab_held;
volatile int     g_ab_foreign_ret = -999;

void mx_holder(void *p)
{
    (void)p;
    (void)mini_os_mutex_lock(g_ab_mx, 1000U);
    g_ab_held = 1;
    for (;;) (void)mini_os_thread_delay_ms(1000U);
}

void mx_foreign(void *p)
{
    (void)p;
    (void)mini_os_thread_delay_ms(60U);
    g_ab_foreign_ret = (int)mini_os_mutex_unlock(g_ab_mx);   /* 非 owner 解锁 */
    for (;;) (void)mini_os_thread_delay_ms(1000U);
}
mini_os_event_group_t *g_ev_busy;
volatile uint32_t g_ev_isr_cnt;
volatile uint32_t g_ev_thread_cnt;

void ev_isr_cb(void *arg)
{
    (void)arg;
    (void)mini_os_event_group_set_isr(g_ev_busy, 0x1U);
    g_ev_isr_cnt++;
}

void ev_waiter(void *p)
{
    mini_os_uint32_t got = 0;
    (void)p;
    for (;;)
    {
        if (mini_os_event_group_wait(g_ev_busy, 0x1U, 100U, &got) == 0)
        {
            g_ev_thread_cnt++;
            (void)mini_os_event_group_clear(g_ev_busy, 0x1U);
        }
    }
}
volatile uint32_t g_tmr_flip_cnt;

void tmr_flip_cb(void *arg)
{
    (void)arg;
    g_tmr_flip_cnt++;
}
volatile int g_ord_log[8];
volatile int g_ord_n;

void ord_worker(void *param)
{
    int me = (int)(intptr_t)param;
    if (g_ord_n < 8) g_ord_log[g_ord_n++] = me;
    for (;;) (void)mini_os_thread_delay_ms(1000U);
}
volatile int g_cleanup_on_delete;

void cleanup_marker(void *arg)
{
    (void)arg;
    g_cleanup_on_delete++;
}

void sleeper_forever(void *param)
{
    (void)param;
    for (;;) (void)mini_os_thread_delay_ms(1000U);
}
volatile int g_soft_fired;

void soft_cb(void *arg)
{
    (void)arg;
    g_soft_fired++;          /* SOFT: 在定时器服务线程上下文执行 */
}
mini_os_mutex_t *g_rec_mx;
volatile int     g_rec_locked;

void rec_low(void *p)
{
    (void)p;
    (void)mini_os_mutex_lock(g_rec_mx, 1000U);
    (void)mini_os_mutex_lock(g_rec_mx, 1000U);   /* 递归第二层 */
    g_rec_locked = 1;
    (void)mini_os_thread_delay_ms(200U);
    (void)mini_os_mutex_unlock(g_rec_mx);
    (void)mini_os_mutex_unlock(g_rec_mx);
    for (;;) (void)mini_os_thread_delay_ms(1000U);
}

void rec_high(void *p)
{
    (void)p;
    (void)mini_os_thread_delay_ms(50U);
    (void)mini_os_mutex_lock(g_rec_mx, 1000U);
    (void)mini_os_mutex_unlock(g_rec_mx);
    for (;;) (void)mini_os_thread_delay_ms(1000U);
}

void dl_hog(void *p)
{
    volatile uint32_t x = 0;
    (void)p;
    for (;;) { x++; }
}

void dl_busy_job(void *p)
{
    volatile uint32_t x = 0;
    (void)p;
    for (;;)
    {
        for (uint32_t i = 0; i < 2000U; i++) { x++; }
        (void)mini_os_deadline_job_finish();
    }
}

void dl_sleeper(void *p)
{
    (void)p;
    for (;;) { (void)mini_os_thread_delay_ms(60U); }
}
mini_os_semaphore_t *g_never_sem;

void dl_blocked_forever(void *p)
{
    (void)p;
    for (;;)
    {
        (void)mini_os_semaphore_take(g_never_sem, (mini_os_tick_t)-1);   /* 永不返回 */
    }
}
volatile int g_wrap_delay_done;
volatile int g_wrap_timeout_done;

void wrap_delay_worker(void *p)
{
    (void)p;
    (void)mini_os_thread_delay_tick(300U);
    g_wrap_delay_done = 1;
    for (;;) (void)mini_os_thread_delay_ms(1000U);
}

void wrap_timeout_worker(void *p)
{
    mini_os_semaphore_t *sm = (mini_os_semaphore_t *)p;
    (void)mini_os_semaphore_take(sm, 300U);   /* 预期 TIMEOUT，且必须跨回绕返回 */
    g_wrap_timeout_done = 1;
    for (;;) (void)mini_os_thread_delay_ms(1000U);
}
