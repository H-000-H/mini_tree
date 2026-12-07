/**
 * @file runtime_cases.cc
 * @brief Runtime 组用例实现: 后端任务 / 协程 / 事件总线 / 命令路由 / 下半部 / 网络
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "runtime_cases.hh"

#include "config.h"
#include "event_bus.h"
#include "mini_critical.h"
#include "status.h"
#include "system_cmd.hpp"
#include "work_queue.h"

#if defined(CONFIG_OS_BARE) && !defined(CONFIG_XTASK_NONE)
#include "xtask.h"
#define TEST_HAS_NATIVE_TASK 1
#elif defined(CONFIG_OS_FREERTOS)
#include "FreeRTOS.h"
#include "task.h"
#define TEST_HAS_NATIVE_TASK 1
#elif defined(CONFIG_OS_RTTHREAD)
#include "rtthread.h"
#define TEST_HAS_NATIVE_TASK 1
#elif defined(CONFIG_OS_MINI_OS)
#include "thread.h"
#define TEST_HAS_NATIVE_TASK 1
#endif

#if defined(CONFIG_BH_WORK_QUEUE) && !(defined(CONFIG_OS_BARE) && defined(CONFIG_XTASK_NONE))
#include "work_queue.h"
#endif

#if defined(CONFIG_LWIP)
#include "lwip/err.h"
#include "lwip/init.h"
#include "lwip/ip_addr.h"
#include "lwip/netif.h"
#include "lwip/pbuf.h"
#include "lwip/tcp.h"
#include "lwip/sys.h"
#include "lwip/timeouts.h"
#include "lwip/tcpip.h"
#include "mini_time.h"
#include "port/tcp/tcp_client.h"

#include <cstring>
#endif

#include <cstdint>
#include <cstdio>

namespace test
{
namespace runtime_backend_task_detail
{
    constexpr std::uint32_t kWaitMs    = 100u;
    constexpr std::uint32_t kStackSize = 1024u;
    constexpr std::uint32_t kTicks     = 8u;
    constexpr std::uint32_t kPollMs    = 5u;

    volatile std::uint32_t g_runs = 0u; /* 任务体执行次数 */
    volatile std::uint32_t g_done = 0u; /* 任务跑到收尾 */

#if defined(CONFIG_BH_WORK_QUEUE) && !(defined(CONFIG_OS_BARE) && defined(CONFIG_XTASK_NONE))
    int                    g_bh_order[16]{};
    int                    g_bh_order_len    = 0;
    bh_work_queue_node_t   g_bh_n_low1{};
    bh_work_queue_node_t   g_bh_n_low2{};
    bh_work_queue_node_t   g_bh_n_low3{};
    bh_work_queue_node_t   g_bh_n_self{};
    bh_work_queue_node_t   g_bh_n_mid{};
    bh_work_queue_node_t   g_bh_n_top{};
    bh_work_queue_handle_t g_bh_h_low1      = nullptr;
    bh_work_queue_handle_t g_bh_h_low2      = nullptr;
    bh_work_queue_handle_t g_bh_h_low3      = nullptr;
    bh_work_queue_handle_t g_bh_h_self      = nullptr;
    bh_work_queue_handle_t g_bh_h_mid       = nullptr;
    bh_work_queue_handle_t g_bh_h_top       = nullptr;
    bool                   g_bh_retriggered = false;

    void bh_record_cb(void* arg) noexcept
    {
        const int tag = static_cast<int>(reinterpret_cast<std::intptr_t>(arg));
        if (g_bh_order_len < 16)
            g_bh_order[g_bh_order_len++] = tag;
    }

    void bh_burst_cb(void* arg) noexcept
    {
        (void)arg;
        if (g_bh_order_len < 16)
            g_bh_order[g_bh_order_len++] = 10;

        /* worker 执行期间一次性触发: 同级 3 节点 FIFO、自身补跑、中优与最高优 */
        if (!g_bh_retriggered)
        {
            g_bh_retriggered = true;
            MINI_IGNORE_RESULT(bh_work_queue_submit(g_bh_h_low1));
            MINI_IGNORE_RESULT(bh_work_queue_submit(g_bh_h_low1));
            MINI_IGNORE_RESULT(bh_work_queue_submit(g_bh_h_low2));
            MINI_IGNORE_RESULT(bh_work_queue_submit(g_bh_h_low3));
            MINI_IGNORE_RESULT(bh_work_queue_submit(g_bh_h_self));
            MINI_IGNORE_RESULT(bh_work_queue_submit(g_bh_h_mid));
            MINI_IGNORE_RESULT(bh_work_queue_submit(g_bh_h_top));
            MINI_IGNORE_RESULT(bh_work_queue_submit(g_bh_h_top));
        }
    }
#endif

#if defined(CONFIG_OS_BARE) && !defined(CONFIG_XTASK_NONE)
    x_task g_task{};

    /* 裸机：普通周期回调任务, 不推 tick 不会被调用 */
    void native_entry(x_task* self) noexcept
    {
        (void)self;
        ++g_runs;
        g_done = 1u;
    }
#elif defined(TEST_HAS_NATIVE_TASK)
    void native_entry(void* param) noexcept
    {
        (void)param;
        ++g_runs;
        g_done = 1u;
#if defined(CONFIG_OS_FREERTOS)
        /* FreeRTOS 任务函数不能 return, 需自删 */
        vTaskDelete(nullptr);
#endif
    }
#endif

    class RuntimeBackendTaskCase final : public TestCase
    {
    public:
        std::uint8_t id() const noexcept override { return 12u; }
        const char*  tag() const noexcept override { return "backend-task"; }
        const char*  title() const noexcept override { return "Native Backend Task"; }
        CaseGroup    group() const noexcept override { return CaseGroup::Runtime; }

        void run() override
        {
            g_runs = 0u;
            g_done = 0u;

#if defined(CONFIG_OS_BARE) && !defined(CONFIG_XTASK_NONE)
            bare_xtask();
#elif defined(CONFIG_OS_FREERTOS)
            freertos_task();
#elif defined(CONFIG_OS_RTTHREAD)
            rtthread_task();
#elif defined(CONFIG_OS_MINI_OS)
            mini_os_task();
#else
            /* XTASK_NONE 等无调度器配置: 无原生任务语义可断言 */
            check("task: no native scheduler in this config, skipped", true);
#endif

#if defined(CONFIG_BH_WORK_QUEUE) && !(defined(CONFIG_OS_BARE) && defined(CONFIG_XTASK_NONE))
            verify_bottom_half();
#endif

            report();
        }

    private:
        void report()
        {
            if (g_runs != 0u)
                std::printf("  task: runs=%lu done=%lu\n", static_cast<unsigned long>(g_runs),
                            static_cast<unsigned long>(g_done));
        }

#if defined(CONFIG_OS_BARE) && !defined(CONFIG_XTASK_NONE)
        /* 裸机原生: xtask 周期任务 */
        void bare_xtask()
        {
#if defined(CONFIG_XTASK_PREEMPT)
            /* 抢占式: 任务池自分配, period=1 每 tick 到期; 每次 poll 只跑一个最高优任务,
             * 故每 tick 后多次 poll 排空就绪队列 */
            const x_task_handle_t handle =
                x_scheduler_task_create("native", 1u, 1u, native_entry, nullptr);
            check("task: preempt task created", handle != 0u);

            check("task: idle until ticked", g_runs == 0u);

            for (std::uint32_t i = 0u; i < kTicks; ++i)
            {
                MINI_IGNORE_RESULT(x_scheduler_tick(&scheduler, 1u));

                const std::uint32_t before = g_runs;
                for (std::uint32_t k = 0u; (k < 8u) && (g_runs == before); ++k)
                    x_scheduler_poll();
            }

            check("task: ran once per tick", g_runs == kTicks);
            check("task: body finished", g_done != 0u);
#else
            g_task = x_task{};

            const x_task_handle_t handle =
                xscheduler_task_create(&g_task, "native", native_entry, 1u);
            check("task: xtask task created", handle != 0u);

            check("task: idle until ticked", g_runs == 0u);

            for (std::uint32_t i = 0u; i < kTicks; ++i)
            {
                MINI_IGNORE_RESULT(x_scheduler_tick(&scheduler, 1u));
                MINI_IGNORE_RESULT(x_task_run(&scheduler));
            }

            check("task: ran once per tick", g_runs == kTicks);
            check("task: body finished", g_done != 0u);
            check("task: scheduler clock advanced", x_scheduler_now() >= kTicks);

            /* TCB 是静态的, 不摘链后续阶段还会被调度到 */
            list_del(&g_task.node);
#endif
        }
#endif
#if defined(CONFIG_OS_FREERTOS)
        void freertos_task()
        {
            TaskHandle_t    handle = nullptr;
            const BaseType_t ok = xTaskCreate(native_entry, "native", 512u, nullptr, 4u, &handle);

            check("task: xTaskCreate OK", ok == pdPASS);
            check("task: handle returned", handle != nullptr);

            /* 轮询等待收尾, 避免读到"计数已写、标志未写"的中间态 */
            for (std::uint32_t waited = 0u; (g_done == 0u) && (waited < kWaitMs); waited += kPollMs)
                vTaskDelay(pdMS_TO_TICKS(kPollMs));

            check("task: body executed", g_runs == 1u);
            check("task: flag set", g_done != 0u);
        }
#endif
#if defined(CONFIG_OS_RTTHREAD)
        void rtthread_task()
        {
            rt_thread_t tid = rt_thread_create("native", native_entry, nullptr, kStackSize, 10u, 10u);
            check("task: rt_thread_create OK", tid != nullptr);
            if (tid == nullptr)
                return;

            check("task: rt_thread_startup OK", rt_thread_startup(tid) == RT_EOK);

            for (std::uint32_t waited = 0u; (g_done == 0u) && (waited < kWaitMs); waited += kPollMs)
                (void)rt_thread_mdelay(static_cast<rt_int32_t>(kPollMs));

            check("task: body executed", g_runs == 1u);
            check("task: flag set", g_done != 0u);
        }
#endif
#if defined(CONFIG_OS_MINI_OS)
        void mini_os_task()
        {
            mini_os_thread_t* tid =
                mini_os_thread_create("native", kStackSize, 6u, native_entry, nullptr);
            check("task: mini_os_thread_create OK", tid != nullptr);
            if (tid == nullptr)
                return;

            for (std::uint32_t waited = 0u; (g_done == 0u) && (waited < kWaitMs); waited += kPollMs)
                (void)mini_os_thread_delay_ms(kPollMs);

            check("task: body executed", g_runs == 1u);
            check("task: flag set", g_done != 0u);
        }
#endif
#if defined(CONFIG_BH_WORK_QUEUE) && !(defined(CONFIG_OS_BARE) && defined(CONFIG_XTASK_NONE))
        void verify_bottom_half()
        {
            bh_work_queue_node_t unbound{};
            check("bh: null handle rejected", bh_work_queue_submit(nullptr) == MINI_ERR_INVAL);
            check("bh: unbound handle rejected",
                  bh_work_queue_submit(&unbound.tok) == MINI_ERR_INVAL);

            g_bh_h_low1 = bh_work_queue_bind_default(&g_bh_n_low1, bh_record_cb, reinterpret_cast<void*>(1));
            g_bh_h_low2 = bh_work_queue_bind_default(&g_bh_n_low2, bh_record_cb, reinterpret_cast<void*>(2));
            g_bh_h_low3 = bh_work_queue_bind_default(&g_bh_n_low3, bh_record_cb, reinterpret_cast<void*>(3));
            g_bh_h_self = bh_work_queue_bind(&g_bh_n_self, bh_burst_cb, nullptr, 1u);
            g_bh_h_mid  = bh_work_queue_bind(&g_bh_n_mid, bh_record_cb, reinterpret_cast<void*>(4), 4u);
            g_bh_h_top  = bh_work_queue_bind(
                &g_bh_n_top, bh_record_cb, reinterpret_cast<void*>(7),
                static_cast<std::uint8_t>(BH_WORK_QUEUE_PRIO_HIGHEST));

            check("bh: bind handles valid",
                  g_bh_h_low1 != nullptr && g_bh_h_low2 != nullptr && g_bh_h_low3 != nullptr &&
                      g_bh_h_self != nullptr && g_bh_h_mid != nullptr && g_bh_h_top != nullptr);

            g_bh_order_len   = 0;
            g_bh_retriggered = false;

#if defined(CONFIG_OS_BARE)
            x_scheduler_poll();
#endif
            check("bh: submit starter OK", bh_work_queue_submit(g_bh_h_self) == MINI_OK);
#if defined(CONFIG_OS_BARE)
            x_scheduler_poll();
#endif

            check_eq("bh: burst total count == 7", static_cast<std::uint32_t>(g_bh_order_len), 7u);
            check_eq("bh: starter 1st run", static_cast<std::uint32_t>(g_bh_order[0]), 10u);
            check_eq("bh: top prio preempted 1st", static_cast<std::uint32_t>(g_bh_order[1]), 7u);
            check_eq("bh: mid prio ran 2nd", static_cast<std::uint32_t>(g_bh_order[2]), 4u);
            check_eq("bh: self rerun prio 1 ran 3rd", static_cast<std::uint32_t>(g_bh_order[3]), 10u);
            check_eq("bh: same-prio 0 FIFO 1st", static_cast<std::uint32_t>(g_bh_order[4]), 1u);
            check_eq("bh: same-prio 0 FIFO 2nd", static_cast<std::uint32_t>(g_bh_order[5]), 2u);
            check_eq("bh: same-prio 0 FIFO 3rd", static_cast<std::uint32_t>(g_bh_order[6]), 3u);
        }
#endif
    };
} // namespace runtime_backend_task_detail
} // namespace test

namespace test
{
namespace runtime_coroutine_detail
{
#if defined(CONFIG_OS_BARE) && !defined(CONFIG_XTASK_NONE) && !defined(CONFIG_XTASK_PREEMPT)
    constexpr int kSeqMax     = 16;
    constexpr int kTickBudget = 40;
    constexpr int kTickLimit  = 20;

    x_task g_task_a{};
    x_task g_task_b{};

    volatile int g_seq[kSeqMax];
    volatile int g_seq_len = 0;
    volatile int g_a_done  = 0;
    volatile int g_b_done  = 0;
    volatile int g_a_runs  = 0;
    volatile int g_b_runs  = 0;

    /* 二进制信号量 + 跨圈时间轮 */
    x_sem_t           g_bin_sem{};
    x_task            g_sem_waiter{};
    volatile mt_err_t g_sem_res_1   = -999;
    volatile mt_err_t g_sem_res_2   = -999;
    volatile int      g_sem_stage   = 0;
    volatile int      g_sem_entries = 0;

    /* 计数信号量 + 任务上下文 give */
    x_sem_t           g_count_sem{};
    x_task            g_give_waiter{};
    volatile int      g_give_stage   = 0;
    volatile mt_err_t g_give_res     = -999;
    volatile int      g_give_entries = 0;

    void push(int code) noexcept
    {
        if (g_seq_len < kSeqMax)
        {
            g_seq[g_seq_len] = code;
            ++g_seq_len;
        }
    }

    void task_a(x_task* t) noexcept
    {
        if (g_a_done != 0)
            return;

        PT_BEGIN(t);

        push('A');
        ++g_a_runs;
        PT_DELAY(t, 3);

        push('a');
        ++g_a_runs;
        PT_DELAY(t, 3);

        push('1');
        ++g_a_runs;
        g_a_done = 1;

        PT_END(t);
    }

    void task_b(x_task* t) noexcept
    {
        if (g_b_done != 0)
            return;

        PT_BEGIN(t);

        push('B');
        ++g_b_runs;
        PT_DELAY(t, 2);

        push('b');
        ++g_b_runs;
        PT_DELAY(t, 4);

        push('2');
        ++g_b_runs;
        g_b_done = 1;

        PT_END(t);
    }

    void sem_waiter_cb(x_task* t) noexcept
    {
        mt_err_t rc = MINI_OK;

        if (g_sem_stage == 3)
            return;

        ++g_sem_entries;
        PT_BEGIN(t);

        /* 阶段 1: 超时 10 tick, 预期第 3 tick 被 give_isr 提前唤醒 */
        g_sem_stage = 1;
        PT_SEM_WAIT(t, &g_bin_sem, 10U, &rc);
        g_sem_res_1 = rc;

        /* 阶段 2: 超时 4 tick, 无人 give, 由时间轮精确超时唤醒 */
        g_sem_stage = 2;
        PT_SEM_WAIT(t, &g_bin_sem, 4U, &rc);
        g_sem_res_2 = rc;

        /* 阶段 3: 验证跨圈延时 (> X_TICK_WHEEL=32) */
        PT_DELAY(t, 35U);
        g_sem_stage = 3;

        PT_END(t);
    }

    void give_waiter_cb(x_task* t) noexcept
    {
        mt_err_t rc = MINI_OK;

        ++g_give_entries;
        PT_BEGIN(t);

        PT_SEM_WAIT(t, &g_count_sem, X_WAIT_FOREVER, &rc);
        g_give_res   = rc;
        g_give_stage = 1;

        PT_END(t);
    }

    int seq_at(int i) noexcept
    {
        return (i < g_seq_len) ? g_seq[i] : 0;
    }

    int find_seq(int code) noexcept
    {
        for (int i = 0; i < g_seq_len; ++i)
        {
            if (g_seq[i] == code)
                return i;
        }
        return -1;
    }
#endif

    class RuntimeCoroutineCase final : public TestCase
    {
    public:
        std::uint8_t id() const noexcept override { return 13u; }
        const char*  tag() const noexcept override { return "coroutine"; }
        const char*  title() const noexcept override { return "Timing-Wheel Coroutines & Bare Semaphore"; }
        CaseGroup    group() const noexcept override { return CaseGroup::Runtime; }

        void run() override
        {
#if defined(CONFIG_OS_BARE) && !defined(CONFIG_XTASK_NONE) && !defined(CONFIG_XTASK_PREEMPT)
            reset();
            spawn();
            verify(drive());
            retire();
            verify_semaphore_and_wheel_wrap();
            verify_counting_and_task_give();
#else
            check("coro: bare xtask backend only, skipped", true);
#endif
        }

    private:
#if defined(CONFIG_OS_BARE) && !defined(CONFIG_XTASK_NONE) && !defined(CONFIG_XTASK_PREEMPT)
        void reset()
        {
            g_seq_len = 0;
            g_a_done  = 0;
            g_b_done  = 0;
            g_a_runs  = 0;
            g_b_runs  = 0;

            for (int i = 0; i < kSeqMax; ++i)
                g_seq[i] = 0;
        }

        void spawn()
        {
            g_task_a = x_task{};
            g_task_b = x_task{};

            const x_task_handle_t ha = xscheduler_task_create(&g_task_a, "coro-a", task_a, 0u);
            const x_task_handle_t hb = xscheduler_task_create(&g_task_b, "coro-b", task_b, 0u);

            check("coro: task A created", ha != 0u);
            check("coro: task B created", hb != 0u);
        }

        int drive()
        {
            int ticks = 0;
            for (; (ticks < kTickBudget) && ((g_a_done == 0) || (g_b_done == 0)); ++ticks)
            {
                MINI_IGNORE_RESULT(x_scheduler_tick(&scheduler, 1u));
                MINI_IGNORE_RESULT(x_task_run(&scheduler));
            }
            return ticks;
        }

        void verify(int ticks)
        {
            check("coro: both coroutines finished", (g_a_done != 0) && (g_b_done != 0));
            check_eq("coro: event count", static_cast<std::uint32_t>(g_seq_len), 6u);
            check_eq("coro: first event from A", static_cast<std::uint32_t>(seq_at(0)), 'A');
            check_eq("coro: second event from B", static_cast<std::uint32_t>(seq_at(1)), 'B');

            const int ia = find_seq('a');
            const int ib = find_seq('b');
            check("coro: shorter delay wakes first", (ia >= 0) && (ib >= 0) && (ib < ia));

            check_eq("coro: A entered 3 times", static_cast<std::uint32_t>(g_a_runs), 3u);
            check_eq("coro: B entered 3 times", static_cast<std::uint32_t>(g_b_runs), 3u);

            std::printf("  coro: events=%d ticks=%d seq=%c%c%c%c%c%c\n", g_seq_len, ticks,
                        static_cast<char>(seq_at(0)), static_cast<char>(seq_at(1)),
                        static_cast<char>(seq_at(2)), static_cast<char>(seq_at(3)),
                        static_cast<char>(seq_at(4)), static_cast<char>(seq_at(5)));

            check("coro: progressed in parallel", ticks <= kTickLimit);
        }

        void retire()
        {
            xscheduler_task_remove(&g_task_a);
            xscheduler_task_remove(&g_task_b);
        }

        void verify_semaphore_and_wheel_wrap()
        {
            std::uint16_t cnt = 99u;

            check("x_sem: binary init OK", x_sem_init_binary(&g_bin_sem) == MINI_OK);
            check("x_sem: binary starts at 0", x_sem_get_count(&g_bin_sem, &cnt) == MINI_OK && cnt == 0u);
            check("x_sem: try_take empty -> TIMEOUT", x_sem_try_take(&g_bin_sem) == MINI_ERR_TIMEOUT);

            g_sem_waiter  = x_task{};
            g_sem_res_1   = -999;
            g_sem_res_2   = -999;
            g_sem_stage   = 0;
            g_sem_entries = 0;

            check("x_sem: waiter task created",
                  xscheduler_task_create(&g_sem_waiter, "sem-wait", sem_waiter_cb, 0u) != 0u);

            /* 首次 poll: 进入阶段 1, 挂入 wait_list + 时间轮 */
            MINI_IGNORE_RESULT(x_task_run(&scheduler));
            check_eq("x_sem: parked in stage 1", static_cast<std::uint32_t>(g_sem_stage), 1u);
            check("x_sem: wait_list non-empty", !list_empty(&g_bin_sem.wait_list));

            /* 推进 2 tick: 无超时无 give, 零轮询不重入回调 */
            for (int i = 0; i < 2; ++i)
            {
                MINI_IGNORE_RESULT(x_scheduler_tick(&scheduler, 1u));
                MINI_IGNORE_RESULT(x_task_run(&scheduler));
            }
            check_eq("x_sem: zero polling while blocked", static_cast<std::uint32_t>(g_sem_entries), 1u);

            /* ISR give: 直接唤醒等待者并取消超时, 计数保持 0 */
            check("x_sem: give_isr wakes waiter", x_sem_give_isr(&g_bin_sem) == MINI_OK);
            check("x_sem: direct handoff keeps count=0",
                  x_sem_get_count(&g_bin_sem, &cnt) == MINI_OK && cnt == 0u);

            MINI_IGNORE_RESULT(x_task_run(&scheduler));
            check("x_sem: stage 1 woke with MINI_OK", g_sem_res_1 == MINI_OK);
            check_eq("x_sem: advanced to stage 2", static_cast<std::uint32_t>(g_sem_stage), 2u);

            /* 推进 4 tick 触发时间轮超时 */
            for (int i = 0; i < 4; ++i)
            {
                MINI_IGNORE_RESULT(x_scheduler_tick(&scheduler, 1u));
                MINI_IGNORE_RESULT(x_task_run(&scheduler));
            }
            check("x_sem: stage 2 timed out cleanly", g_sem_res_2 == MINI_ERR_TIMEOUT);
            check("x_sem: wait_list detached on timeout", list_empty(&g_bin_sem.wait_list));

            /* 跨圈延时 35 ticks > 32 槽: 第 34 tick 未醒, 第 35 tick 准时醒 */
            for (int i = 0; i < 34; ++i)
            {
                MINI_IGNORE_RESULT(x_scheduler_tick(&scheduler, 1u));
                MINI_IGNORE_RESULT(x_task_run(&scheduler));
            }
            check("wheel: still sleeping at tick 34", g_sem_stage != 3);

            MINI_IGNORE_RESULT(x_scheduler_tick(&scheduler, 1u));
            MINI_IGNORE_RESULT(x_task_run(&scheduler));
            check_eq("wheel: multi-round woke on tick 35", static_cast<std::uint32_t>(g_sem_stage), 3u);

            xscheduler_task_remove(&g_sem_waiter);
            x_sem_destroy(&g_bin_sem);
        }

        /* 计数信号量 init/give/try_take/上限 + 任务上下文 give 唤醒 */
        void verify_counting_and_task_give()
        {
            std::uint16_t cnt = 0u;

            check("x_sem: counting init(4,2)", x_sem_init(&g_count_sem, 4u, 2u) == MINI_OK);
            check("x_sem: counting starts at 2",
                  x_sem_get_count(&g_count_sem, &cnt) == MINI_OK && cnt == 2u);

            check("x_sem: take #1 OK", x_sem_try_take(&g_count_sem) == MINI_OK);
            check("x_sem: take #2 OK", x_sem_try_take(&g_count_sem) == MINI_OK);
            check("x_sem: take empty -> TIMEOUT",
                  x_sem_try_take(&g_count_sem) == MINI_ERR_TIMEOUT);

            bool filled = true;
            for (int i = 0; i < 4; ++i)
            {
                if (x_sem_give(&g_count_sem) != MINI_OK)
                    filled = false;
            }
            check("x_sem: give fills to max", filled);
            check("x_sem: saturated count=4",
                  x_sem_get_count(&g_count_sem, &cnt) == MINI_OK && cnt == 4u);
            check("x_sem: give at max -> BUSY", x_sem_give(&g_count_sem) == MINI_ERR_BUSY);

            check("x_sem: init max=0 rejected",
                  x_sem_init(&g_count_sem, 0u, 0u) == MINI_ERR_INVAL);
            check("x_sem: init init>max rejected",
                  x_sem_init(&g_count_sem, 2u, 3u) == MINI_ERR_INVAL);
            check("x_sem: give null rejected", x_sem_give(nullptr) == MINI_ERR_INVAL);

            /* 任务上下文 give 唤醒等待者 (非 ISR 路径) */
            check("x_sem: give-waiter binary init", x_sem_init_binary(&g_count_sem) == MINI_OK);
            g_give_stage   = 0;
            g_give_res     = -999;
            g_give_entries = 0;
            g_give_waiter  = x_task{};

            check("x_sem: give-waiter created",
                  xscheduler_task_create(&g_give_waiter, "give-wait", give_waiter_cb, 0u) != 0u);

            MINI_IGNORE_RESULT(x_task_run(&scheduler));
            check_eq("x_sem: give-waiter parked",
                     static_cast<std::uint32_t>(g_give_entries), 1u);
            check("x_sem: give-waiter on list", !list_empty(&g_count_sem.wait_list));

            check("x_sem: task-context give OK", x_sem_give(&g_count_sem) == MINI_OK);

            MINI_IGNORE_RESULT(x_task_run(&scheduler));
            check_eq("x_sem: give-waiter resumed",
                     static_cast<std::uint32_t>(g_give_stage), 1u);
            check("x_sem: give-waiter got MINI_OK", g_give_res == MINI_OK);

            xscheduler_task_remove(&g_give_waiter);
            x_sem_destroy(&g_count_sem);
        }
#endif
    };
} // namespace runtime_coroutine_detail
} // namespace test

namespace test
{
namespace runtime_event_bus_detail
{
    constexpr std::uint32_t kRangeA       = 100u;
    constexpr std::uint32_t kRangeW       = 10u;
    constexpr std::uint32_t kRangeBMin    = 200u;
    constexpr std::uint32_t kRangeBMax    = 209u;
    constexpr std::uint32_t kUnsubscribed = 999u;

    volatile std::uint32_t g_hit_a    = 0u;
    volatile std::uint32_t g_hit_b    = 0u;
    volatile std::uint32_t g_last_id  = 0u;
    volatile std::uint32_t g_last_arg = 0u;

    void on_a(const struct event* ev, void* user) noexcept
    {
        (void)user;
        ++g_hit_a;
        g_last_id  = ev->id;
        g_last_arg = static_cast<std::uint32_t>(ev->arg);
    }

    void on_b(const struct event* ev, void* user) noexcept
    {
        (void)ev;
        (void)user;
        ++g_hit_b;
    }

    class RuntimeEventBusCase final : public TestCase
    {
    public:
        std::uint8_t id() const noexcept override { return 14u; }
        const char*  tag() const noexcept override { return "event-bus"; }
        const char*  title() const noexcept override { return "Event Bus (subscribe/dispatch/overflow)"; }
        CaseGroup    group() const noexcept override { return CaseGroup::Runtime; }

        void run() override
        {
            restart();
            subscribe();
            dispatch();
            unmatched();
            overflow();
            seal();
            shutdown();
        }

    private:
        void restart()
        {
            g_hit_a = 0u;
            g_hit_b = 0u;

            /* 框架启动时已按后端默认方式起过总线; 这里接管并切到手动推进模式 */
            event_bus_stop();
            check("bus: re-init OK", event_bus_init() == MINI_OK);
            check("bus: manual poll mode", event_bus_start_poll() == MINI_OK);
            check("bus: duplicate start rejected", event_bus_start_poll() == MINI_ERR_STATE);
        }

        void subscribe()
        {
            check("bus: subscribe range A",
                  event_bus_subscribe(kRangeA, kRangeA + kRangeW - 1u, on_a, nullptr) == MINI_OK);
            check("bus: subscribe range B",
                  event_bus_subscribe(kRangeBMin, kRangeBMax, on_b, nullptr) == MINI_OK);
        }

        void dispatch()
        {
            check("bus: post into range A", event_bus_post(kRangeA + 5u, 0x5Au) == MINI_OK);
            check_eq("bus: one event per poll", static_cast<std::uint32_t>(event_bus_poll()), 1u);
            check_eq("bus: A hit once", g_hit_a, 1u);
            check_eq("bus: B untouched", g_hit_b, 0u);
            check_eq("bus: arg passed through", g_last_arg, 0x5Au);
            check_eq("bus: event id delivered", g_last_id, kRangeA + 5u);

            check("bus: post into range B", event_bus_post(kRangeBMin + 5u, 0u) == MINI_OK);
            check_eq("bus: B event consumed", static_cast<std::uint32_t>(event_bus_poll()), 1u);
            check_eq("bus: B hit once", g_hit_b, 1u);
        }

        void unmatched()
        {
            /* 无人订阅的 ID: 被消费但不命中任何人, 也不算丢弃 */
            const std::uint32_t drop_before =
                static_cast<std::uint32_t>(event_bus_dropped_count());

            check("bus: post unsubscribed id", event_bus_post(kUnsubscribed, 0u) == MINI_OK);
            check_eq("bus: unsubscribed event still consumed",
                     static_cast<std::uint32_t>(event_bus_poll()), 1u);
            check_eq("bus: A unchanged", g_hit_a, 1u);
            check_eq("bus: B unchanged", g_hit_b, 1u);
            check_eq("bus: not counted as dropped",
                     static_cast<std::uint32_t>(event_bus_dropped_count()), drop_before);
        }

        void overflow()
        {
            /* 手动模式下无人抢占, 可稳定打满队列 */
            const std::uint32_t drop_before =
                static_cast<std::uint32_t>(event_bus_dropped_count());
            std::uint32_t accepted = 0u;

            for (std::uint32_t i = 0u; i < CONFIG_EVENT_BUS_QUEUE_LEN; ++i)
            {
                if (event_bus_post(kRangeA, i) == MINI_OK)
                    ++accepted;
            }
            check_eq("bus: queue accepts full depth", accepted, CONFIG_EVENT_BUS_QUEUE_LEN);
            check("bus: further post rejected", event_bus_post(kRangeA, 0u) == MINI_ERR_NOSPC);
            check("bus: dropped counter grows",
                  static_cast<std::uint32_t>(event_bus_dropped_count()) > drop_before);
            check_eq("bus: one poll drains the queue",
                     static_cast<std::uint32_t>(event_bus_poll()), CONFIG_EVENT_BUS_QUEUE_LEN);
            check_eq("bus: A got every queued event", g_hit_a, 1u + CONFIG_EVENT_BUS_QUEUE_LEN);
            check_eq("bus: queue empty again", static_cast<std::uint32_t>(event_bus_poll()), 0u);
        }

        void seal()
        {
            /* 封表后不再接受订阅 */
            event_bus_seal();
            check("bus: subscribe after seal rejected",
                  event_bus_subscribe(300u, 301u, on_b, nullptr) == MINI_ERR_NOTSUPP);
        }

        void shutdown()
        {
            std::printf("  bus: A=%lu B=%lu dropped=%lu\n",
                        static_cast<unsigned long>(g_hit_a),
                        static_cast<unsigned long>(g_hit_b),
                        static_cast<unsigned long>(event_bus_dropped_count()));
            event_bus_stop();
        }
    };
} // namespace runtime_event_bus_detail
} // namespace test

namespace test
{
namespace runtime_syscmd_detail
{
    struct SumArgs
    {
        std::uint32_t a;
        std::uint32_t b;
    };

    struct OtherArgs
    {
        std::uint32_t x;
    };

    constexpr const char* kPingName = "t_ping";
    constexpr const char* kSumName  = "t_sum";
    constexpr const char* kFailName = "t_fail";
    constexpr const char* kLongName = "this_name_is_way_too_long_for_cmd";

    /* 容量用例的临时命令名统一 tNN, 清场时按同规则回收 */
    constexpr std::uint32_t kScratchBase  = 0u;
    constexpr std::uint32_t kScratchCount = CONFIG_SYS_CMD_MAX_COUNT + 2u;

    volatile std::uint32_t g_sum  = 0u;
    volatile std::uint32_t g_ping = 0u;

    void scratch_name(char (&buf)[8], std::uint32_t index) noexcept
    {
        std::snprintf(buf, sizeof(buf), "t%02u", static_cast<unsigned>(index));
    }

    class RuntimeSysCmdCase final : public TestCase
    {
    public:
        std::uint8_t id() const noexcept override { return 15u; }
        const char*  tag() const noexcept override { return "syscmd"; }
        const char*  title() const noexcept override { return "Command Router (SystemCmd)"; }
        CaseGroup    group() const noexcept override { return CaseGroup::Runtime; }

        void run() override
        {
            SystemCmd cmd;

            clear_table(cmd);
            register_commands(cmd);
            dispatch_commands(cmd);
            type_mismatch(cmd);
            callback_failure(cmd);
            name_guards(cmd);
            capacity(cmd);
            unregister(cmd);
            cleanup(cmd);
        }

    private:
        void clear_table(SystemCmd& cmd)
        {
            /* 静态表: 先清干净, 避免受别处注册影响 */
            for (std::uint32_t i = kScratchBase; i < kScratchCount; ++i)
            {
                char name[8] = {};
                scratch_name(name, i);
                (void)cmd.unregister_cmd(name);
            }

            check("cmd: table starts empty", cmd.count() == 0u);
        }

        void register_commands(SystemCmd& cmd)
        {
            check("cmd: register no-arg command",
                  cmd.register_cmd<void>(kPingName, []() {
                      ++g_ping;
                      return true;
                  }) == MINI_OK);

            check("cmd: register command with args",
                  cmd.register_cmd<SumArgs>(kSumName, [](const SumArgs& args, void*) {
                      g_sum = args.a + args.b;
                      return true;
                  }) == MINI_OK);

            check("cmd: two commands in table", cmd.count() == 2u);
        }

        void dispatch_commands(SystemCmd& cmd)
        {
            check("cmd: dispatch no-arg", cmd.dispatch_secure<void>(kPingName) == MINI_OK);
            check_eq("cmd: no-arg callback ran", g_ping, 1u);

            SumArgs args{ 3u, 4u };
            check("cmd: dispatch with args", cmd.dispatch_secure<SumArgs>(kSumName, args) == MINI_OK);
            check_eq("cmd: args passed to callback", g_sum, 7u);

            check("cmd: unknown command returns NODEV",
                  cmd.dispatch_secure<void>("no_such_cmd") == MINI_ERR_NODEV);
        }

        void type_mismatch(SystemCmd& cmd)
        {
            /* 类型令牌不匹配: 拿另一个结构体去调必须拒绝 */
            OtherArgs other{ 9u };
            check("cmd: type mismatch rejected",
                  cmd.dispatch_secure<OtherArgs>(kSumName, other) == MINI_ERR_NOTSUPP);
        }

        void callback_failure(SystemCmd& cmd)
        {
            check("cmd: register always-failing command",
                  cmd.register_cmd<void>(kFailName, []() { return false; }) == MINI_OK);
            check("cmd: callback false reported as failure",
                  cmd.dispatch_secure<void>(kFailName) == MINI_ERR_INVAL);
        }

        void name_guards(SystemCmd& cmd)
        {
            check("cmd: duplicate name rejected",
                  cmd.register_cmd<void>(kPingName, []() { return true; }) == MINI_ERR_BUSY);
            check("cmd: oversized name rejected",
                  cmd.register_cmd<void>(kLongName, []() { return true; }) == MINI_ERR_INVAL);
            check("cmd: null name rejected",
                  cmd.register_cmd<void>(nullptr, []() { return true; }) == MINI_ERR_INVAL);

            check("cmd: has_cmd hit", cmd.has_cmd(kPingName));
            check("cmd: has_cmd miss", !cmd.has_cmd("no_such_cmd"));
        }

        void capacity(SystemCmd& cmd)
        {
            /* 容量: CONFIG_SYS_CMD_MAX_COUNT 条之后必须 NOSPC */
            std::uint32_t registered = 0u;
            int           overflow   = MINI_OK;

            for (std::uint32_t i = kScratchBase; i < kScratchCount; ++i)
            {
                char name[8] = {};
                scratch_name(name, i);

                const int ret = cmd.register_cmd<void>(name, []() { return true; });
                if (ret == MINI_OK)
                {
                    ++registered;
                }
                else
                {
                    overflow = ret;
                    break;
                }
            }

            check_eq("cmd: table filled to capacity", static_cast<std::uint32_t>(cmd.count()),
                     CONFIG_SYS_CMD_MAX_COUNT);
            check("cmd: overflow returns NOSPC", overflow == MINI_ERR_NOSPC);

            std::printf("  cmd: registered %lu scratch commands, limit %lu\n",
                        static_cast<unsigned long>(registered),
                        static_cast<unsigned long>(CONFIG_SYS_CMD_MAX_COUNT));
        }

        void unregister(SystemCmd& cmd)
        {
            SumArgs args{ 1u, 1u };

            check("cmd: unregister existing command", cmd.unregister_cmd(kSumName) == MINI_OK);
            check("cmd: dispatch after unregister misses",
                  cmd.dispatch_secure<SumArgs>(kSumName, args) == MINI_ERR_NODEV);
            check("cmd: unregister again rejected", cmd.unregister_cmd(kSumName) == MINI_ERR_NODEV);
        }

        void cleanup(SystemCmd& cmd)
        {
            /* 清场, 避免影响后续阶段 */
            for (std::uint32_t i = kScratchBase; i < kScratchCount; ++i)
            {
                char name[8] = {};
                scratch_name(name, i);
                (void)cmd.unregister_cmd(name);
            }
            (void)cmd.unregister_cmd(kPingName);
            (void)cmd.unregister_cmd(kFailName);

            check("cmd: table empty after cleanup", cmd.count() == 0u);
        }
    };
} // namespace runtime_syscmd_detail
} // namespace test

namespace test
{
#if defined(CONFIG_BH_WORK_QUEUE) && !(defined(CONFIG_OS_BARE) && defined(CONFIG_XTASK_NONE))
namespace runtime_bottom_half_detail
{
    /* 必须大于任何合法级数 (上限 32), 才能证明同级节点数不受级数限制 */
    constexpr std::uint32_t kManyNodes = 40u;
    constexpr std::uint32_t kLogMax    = 256u;
    constexpr std::uint32_t kPollMs    = 5u;
    constexpr std::uint32_t kWaitMs    = 1000u;
    constexpr std::uint32_t kBarePolls = 8u;

    volatile std::uint32_t g_log[kLogMax]{};
    volatile std::uint32_t g_log_len = 0u;

    /* 批量提交保护: 关中断期间调度器无法切到 worker, 等价于 ISR 内连续 submit */
    class BhBatchGuard
    {
    public:
        BhBatchGuard() noexcept : state_(mini_critical_enter())
        {
        }
        ~BhBatchGuard() noexcept
        {
            mini_critical_exit(state_);
        }

        BhBatchGuard(const BhBatchGuard&)            = delete;
        BhBatchGuard& operator=(const BhBatchGuard&) = delete;

    private:
        mini_irq_state_t state_;
    };

    bh_work_queue_node_t   g_many[kManyNodes]{};
    bh_work_queue_node_t   g_lvl_a[BH_WORK_QUEUE_PRIO_LEVELS]{};
    bh_work_queue_node_t   g_lvl_b[BH_WORK_QUEUE_PRIO_LEVELS]{};
    bh_work_queue_node_t   g_self{};
    bh_work_queue_node_t   g_peer{};
    bh_work_queue_node_t   g_urgent{};
    bh_work_queue_node_t   g_clamp{};
    bh_work_queue_node_t   g_reject{};
    bh_work_queue_handle_t g_self_h      = nullptr;
    bh_work_queue_handle_t g_peer_h      = nullptr;
    bh_work_queue_handle_t g_urgent_h    = nullptr;
    bh_work_queue_handle_t g_clamp_h     = nullptr;
    volatile std::uint32_t g_rerun_fired = 0u;

    /* 多级交错压测: 4 级 × 8 个, 模拟中断里连发不同优先级的活 */
    constexpr std::uint32_t kMixedLevels = 4u;
    constexpr std::uint32_t kMixedPerLvl = 8u;

    bh_work_queue_node_t   g_mixed[kMixedLevels][kMixedPerLvl]{};
    bh_work_queue_node_t   g_chain_a{};
    bh_work_queue_node_t   g_chain_b{};
    bh_work_queue_node_t   g_chain_c{};
    bh_work_queue_handle_t g_chain_a_h     = nullptr;
    bh_work_queue_handle_t g_chain_b_h     = nullptr;
    bh_work_queue_handle_t g_chain_c_h     = nullptr;
    bh_work_queue_node_t   g_storm{};
    bh_work_queue_handle_t g_storm_h       = nullptr;
    volatile std::uint32_t g_storm_count   = 0u;

    /* 取 base[i] (禁止内联): submit 可能触发抢占, 避免编译器把地址缓存成寄存器递增 */
    MINI_NO_INLINE bh_work_queue_node_t* bh_node_at(bh_work_queue_node_t* base,
                                                    std::uint32_t i) noexcept
    {
        return base + i;
    }

    void log_push(std::uint32_t tag) noexcept
    {
        if (g_log_len < kLogMax)
            g_log[g_log_len] = tag;
        ++g_log_len;
    }

    void record_cb(void* arg) noexcept
    {
        log_push(static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(arg)));
    }

    /* 自身 (prio 2) 首跑期间: 同级 peer 先到、自身补跑、最高优 urgent 插队 */
    void rerun_cb(void* arg) noexcept
    {
        (void)arg;
        log_push(100u);

        if (g_rerun_fired == 0u)
        {
            g_rerun_fired = 1u;
            MINI_IGNORE_RESULT(bh_work_queue_submit(g_peer_h));
            MINI_IGNORE_RESULT(bh_work_queue_submit(g_self_h));
            MINI_IGNORE_RESULT(bh_work_queue_submit(g_urgent_h));
        }
    }

    /* 链式触发: A(最低) 里提交 B(最高), B 里再提交 C(中) */
    void chain_a_cb(void* arg) noexcept
    {
        (void)arg;
        log_push(1u);
        MINI_IGNORE_RESULT(bh_work_queue_submit(g_chain_b_h));
    }

    void chain_b_cb(void* arg) noexcept
    {
        (void)arg;
        log_push(2u);
        MINI_IGNORE_RESULT(bh_work_queue_submit(g_chain_c_h));
    }

    /* 首跑回调里连提自己 4 次, 后 3 次应被 RERUN 合并, 只补跑一次 */
    void storm_cb(void* arg) noexcept
    {
        (void)arg;
        log_push(9u);

        if (g_storm_count == 0u)
        {
            g_storm_count = 1u;
            for (std::uint32_t i = 0u; i < 4u; ++i)
                MINI_IGNORE_RESULT(bh_work_queue_submit(g_storm_h));
        }
    }

    void bh_delay_ms(std::uint32_t ms) noexcept
    {
#if defined(CONFIG_OS_BARE) && !defined(CONFIG_XTASK_NONE)
        (void)ms;
        MINI_IGNORE_RESULT(x_scheduler_tick(&scheduler, 1u));
#elif defined(CONFIG_OS_FREERTOS)
        vTaskDelay(pdMS_TO_TICKS(ms));
#elif defined(CONFIG_OS_RTTHREAD)
        (void)rt_thread_mdelay(static_cast<rt_int32_t>(ms));
#elif defined(CONFIG_OS_MINI_OS)
        (void)mini_os_thread_delay_ms(ms);
#else
        (void)ms;
#endif
    }

    /* 等到 worker 排空队列: 裸机推进调度器, RTOS 轮询计数 */
    void bh_wait_for(std::uint32_t expect) noexcept
    {
#if defined(CONFIG_OS_BARE) && !defined(CONFIG_XTASK_NONE)
        for (std::uint32_t i = 0u; (i < kBarePolls) && (g_log_len < expect); ++i)
            x_scheduler_poll();
#else
        for (std::uint32_t waited = 0u; (g_log_len < expect) && (waited < kWaitMs);
             waited += kPollMs)
            bh_delay_ms(kPollMs);
#endif
    }

    bool bh_log_is_fifo_from(std::uint32_t base) noexcept
    {
        for (std::uint32_t i = 0u; (i < kManyNodes) && (i < g_log_len); ++i)
        {
            if (g_log[i] != base + i)
                return false;
        }
        return true;
    }

    class RuntimeBottomHalfCase final : public TestCase
    {
    public:
        std::uint8_t id() const noexcept override { return 17u; }
        const char*  tag() const noexcept override { return "bottom-half"; }
        const char*  title() const noexcept override { return "Bottom Half (unbounded FIFO / CLZ / rerun)"; }
        CaseGroup    group() const noexcept override { return CaseGroup::Runtime; }

        void run() override
        {
            reject_invalid();
            many_same_prio();
            all_levels();
            clamp_prio();
            rerun_and_preempt();
            mixed_priority_burst();
            chain_trigger();
            rerun_storm();
            poll_no_duplicate();
        }

    private:
        void reject_invalid()
        {
            check("bh17: null handle rejected",
                  bh_work_queue_submit(nullptr) == MINI_ERR_INVAL);
            check("bh17: unbound handle rejected",
                  bh_work_queue_submit(&g_reject.tok) == MINI_ERR_INVAL);
            check("bh17: bind null node returns NULL",
                  bh_work_queue_bind(nullptr, record_cb, nullptr, 0u) == nullptr);
            check("bh17: bind null fn returns NULL",
                  bh_work_queue_bind(&g_reject, nullptr, nullptr, 0u) == nullptr);
        }

        /* 40 个节点压同一优先级: 超出任何级数, 仍严格 FIFO 且重复提交只执行一次 */
        void many_same_prio()
        {
            g_log_len = 0u;

            bool bind_ok   = true;
            bool submit_ok = true;

            auto run_batch = [&](bool duplicate) {
                for (std::uint32_t i = 0u; i < kManyNodes; ++i)
                {
                    bh_work_queue_node_t*  node = bh_node_at(g_many, i);
                    bh_work_queue_handle_t h    = bh_work_queue_bind(
                        node, record_cb,
                        reinterpret_cast<void*>(static_cast<std::uintptr_t>(1000u + i)), 0u);

                    if (h == nullptr)
                    {
                        bind_ok = false;
                        return;
                    }
                    if (bh_work_queue_submit(h) != MINI_OK)
                    {
                        submit_ok = false;
                        return;
                    }
                    /* 攒批模型下再提一次验证队列内去重; 立即消费模型下已回 IDLE 则不重复提 */
                    if (duplicate && bh_work_queue_submit(h) != MINI_OK)
                    {
                        submit_ok = false;
                        return;
                    }
                }
            };

            {
                /* 关中断攒批, 模拟 ISR 连续提交 */
                BhBatchGuard guard;
                run_batch(true);
            }

            check("bh17: bind 40 nodes", bind_ok);
            check("bh17: submit 40 nodes", submit_ok);

            bh_wait_for(kManyNodes);

            check_eq("bh17: all 40 ran exactly once", g_log_len, kManyNodes);
            check("bh17: 40 same-prio strictly FIFO", bh_log_is_fifo_from(1000u));
        }

        /* 遍历全部优先级级数, 每级 2 个节点: 高优先跑, 同级保序 */
        void all_levels()
        {
            g_log_len = 0u;

            bool all_submitted = true;
            {
                BhBatchGuard guard;

                for (std::uint32_t p = 0u; p < BH_WORK_QUEUE_PRIO_LEVELS; ++p)
                {
                    bh_work_queue_handle_t ha = bh_work_queue_bind(
                        bh_node_at(g_lvl_a, p), record_cb,
                        reinterpret_cast<void*>(static_cast<std::uintptr_t>(p * 10u + 1u)),
                        static_cast<std::uint8_t>(p));
                    bh_work_queue_handle_t hb = bh_work_queue_bind(
                        bh_node_at(g_lvl_b, p), record_cb,
                        reinterpret_cast<void*>(static_cast<std::uintptr_t>(p * 10u + 2u)),
                        static_cast<std::uint8_t>(p));

                    if (ha == nullptr || hb == nullptr ||
                        bh_work_queue_submit(ha) != MINI_OK ||
                        bh_work_queue_submit(hb) != MINI_OK)
                    {
                        all_submitted = false;
                        break;
                    }
                }
            }

            check("bh17: bind+submit every prio level", all_submitted);

            const std::uint32_t expect = BH_WORK_QUEUE_PRIO_LEVELS * 2u;
            bh_wait_for(expect);
            check_eq("bh17: all levels total", g_log_len, expect);

            bool order_ok = true;
            for (std::uint32_t i = 0u; i < BH_WORK_QUEUE_PRIO_LEVELS; ++i)
            {
                /* 攒批后按 CLZ 从最高级往下跑 */
                const std::uint32_t p = BH_WORK_QUEUE_PRIO_LEVELS - 1u - i;
                if ((i * 2u + 1u) >= g_log_len || (i * 2u) >= g_log_len)
                {
                    order_ok = false;
                    break;
                }
                if (g_log[i * 2u] != p * 10u + 1u || g_log[i * 2u + 1u] != p * 10u + 2u)
                    order_ok = false;
            }

            check("bh17: CLZ descends + same-level FIFO", order_ok);
        }

        /* prio 超过 LEVELS-1 必须钳到最高级, 且与合法最高级同队 FIFO */
        void clamp_prio()
        {
            g_log_len = 0u;

            bh_work_queue_handle_t legal = bh_work_queue_bind(
                &g_reject, record_cb,
                reinterpret_cast<void*>(static_cast<std::uintptr_t>(7u)),
                static_cast<std::uint8_t>(BH_WORK_QUEUE_PRIO_HIGHEST));
            g_clamp_h = bh_work_queue_bind(
                &g_clamp, record_cb,
                reinterpret_cast<void*>(static_cast<std::uintptr_t>(8u)),
                static_cast<std::uint8_t>(200u)); /* 远超上限 */

            check("bh17: clamp handle valid", legal != nullptr && g_clamp_h != nullptr);
            if (legal != nullptr && g_clamp_h != nullptr)
            {
                BhBatchGuard guard;
                MINI_IGNORE_RESULT(bh_work_queue_submit(legal));
                MINI_IGNORE_RESULT(bh_work_queue_submit(g_clamp_h));
            }

            bh_wait_for(2u);
            check_eq("bh17: clamped node ran", g_log_len, 2u);
            bool pair = false;
            if (g_log_len >= 2u)
                pair = (g_log[0] == 7u && g_log[1] == 8u);
            check("bh17: clamped = highest prio, FIFO with peer", pair);
        }

        /* 回调内再次提交自身 (RERUN) + 同级 peer + 最高优插队 */
        void rerun_and_preempt()
        {
            g_log_len     = 0u;
            g_rerun_fired = 0u;

            g_self_h = bh_work_queue_bind(&g_self, rerun_cb, nullptr, 2u);
            g_peer_h = bh_work_queue_bind(
                &g_peer, record_cb,
                reinterpret_cast<void*>(static_cast<std::uintptr_t>(202u)), 2u);
            g_urgent_h = bh_work_queue_bind(
                &g_urgent, record_cb,
                reinterpret_cast<void*>(static_cast<std::uintptr_t>(999u)),
                static_cast<std::uint8_t>(BH_WORK_QUEUE_PRIO_HIGHEST));

            check("bh17: rerun handles valid",
                  g_self_h != nullptr && g_peer_h != nullptr && g_urgent_h != nullptr);

            MINI_IGNORE_RESULT(bh_work_queue_submit(g_self_h));
            bh_wait_for(4u);

            check_eq("bh17: rerun total 4 runs", g_log_len, 4u);
            if (g_log_len >= 4u)
            {
                check_eq("bh17: self first run", g_log[0], 100u);
                check_eq("bh17: urgent preempted", g_log[1], 999u);
                check_eq("bh17: same-prio peer before rerun", g_log[2], 202u);
                check_eq("bh17: self rerun last", g_log[3], 100u);
            }
        }

        /* 4 级 × 8 个交错提交: 全局严格降序, 同级按提交顺序 FIFO */
        void mixed_priority_burst()
        {
            g_log_len = 0u;

            bool ok = true;
            {
                BhBatchGuard guard;

                for (std::uint32_t round = 0u; (round < kMixedPerLvl) && ok; ++round)
                {
                    for (std::uint32_t p = 0u; p < kMixedLevels; ++p)
                    {
                        bh_work_queue_node_t* node = bh_node_at(&g_mixed[p][0], round);
                        bh_work_queue_handle_t h   = bh_work_queue_bind(
                            node, record_cb,
                            reinterpret_cast<void*>(static_cast<std::uintptr_t>(p * 100u + round)),
                            static_cast<std::uint8_t>(p));

                        if ((h == nullptr) || (bh_work_queue_submit(h) != MINI_OK))
                        {
                            ok = false;
                            break;
                        }
                    }
                }
            }

            check("bh17: mixed bind+submit", ok);

            const std::uint32_t expect = kMixedLevels * kMixedPerLvl;
            bh_wait_for(expect);
            check_eq("bh17: mixed total", g_log_len, expect);

            bool          order = true;
            std::uint32_t idx   = 0u;

            for (std::uint32_t i = 0u; (i < kMixedLevels) && order; ++i)
            {
                const std::uint32_t p = kMixedLevels - 1u - i;

                for (std::uint32_t r = 0u; r < kMixedPerLvl; ++r, ++idx)
                {
                    if ((idx >= g_log_len) || (g_log[idx] != p * 100u + r))
                    {
                        order = false;
                        break;
                    }
                }
            }
            check("bh17: mixed desc + per-level FIFO", order);
        }

        /* 链式: A(最低) 提交 B(最高), B 提交 C(中), 预期严格 A -> B -> C */
        void chain_trigger()
        {
            g_log_len   = 0u;
            g_chain_a_h = bh_work_queue_bind(&g_chain_a, chain_a_cb, nullptr, 0u);
            g_chain_b_h = bh_work_queue_bind(
                &g_chain_b, chain_b_cb, nullptr,
                static_cast<std::uint8_t>(BH_WORK_QUEUE_PRIO_HIGHEST));
            g_chain_c_h = bh_work_queue_bind(
                &g_chain_c, record_cb,
                reinterpret_cast<void*>(static_cast<std::uintptr_t>(3u)), 1u);

            check("bh17: chain handles",
                  (g_chain_a_h != nullptr) && (g_chain_b_h != nullptr) &&
                      (g_chain_c_h != nullptr));
            if ((g_chain_a_h == nullptr) || (g_chain_b_h == nullptr) || (g_chain_c_h == nullptr))
                return;

            MINI_IGNORE_RESULT(bh_work_queue_submit(g_chain_a_h));
            bh_wait_for(3u);

            check_eq("bh17: chain total", g_log_len, 3u);
            bool seq = false;
            if (g_log_len >= 3u)
                seq = (g_log[0] == 1u) && (g_log[1] == 2u) && (g_log[2] == 3u);
            check("bh17: chain A -> B -> C", seq);
        }

        /* 回调内连提自己 4 次: RERUN 合并, 只补跑一次 */
        void rerun_storm()
        {
            g_log_len     = 0u;
            g_storm_count = 0u;
            g_storm_h     = bh_work_queue_bind(&g_storm, storm_cb, nullptr, 5u);

            check("bh17: storm handle", g_storm_h != nullptr);
            if (g_storm_h == nullptr)
                return;

            MINI_IGNORE_RESULT(bh_work_queue_submit(g_storm_h));
            bh_wait_for(2u);

            check_eq("bh17: rerun storm coalesced to 2", g_log_len, 2u);
        }

        /* submit 后连续手动 poll: 与 worker 协同, 节点只执行一次 */
        void poll_no_duplicate()
        {
            g_log_len = 0u;

            bh_work_queue_handle_t h = bh_work_queue_bind(
                bh_node_at(g_many, 0u), record_cb,
                reinterpret_cast<void*>(static_cast<std::uintptr_t>(55u)), 0u);

            check("bh17: poll handle", h != nullptr);
            if (h == nullptr)
                return;

            MINI_IGNORE_RESULT(bh_work_queue_submit(h));
            bh_work_queue_poll();
            bh_work_queue_poll();

            bh_wait_for(1u);
            check_eq("bh17: poll executes once", g_log_len, 1u);
        }
    };
} // namespace runtime_bottom_half_detail
#else /* 未启用 WORK_QUEUE, 或裸机且无 xtask: 本阶段无可用 worker */
namespace runtime_bottom_half_detail
{
    class RuntimeBottomHalfCase final : public TestCase
    {
    public:
        std::uint8_t id() const noexcept override { return 17u; }
        const char*  tag() const noexcept override { return "bottom-half"; }
        const char*  title() const noexcept override { return "Bottom Half (unbounded FIFO / CLZ / rerun)"; }
        CaseGroup    group() const noexcept override { return CaseGroup::Runtime; }

        void run() override
        {
            check("bh17: bottom half disabled in this config, skipped", true);
        }
    };
} // namespace runtime_bottom_half_detail
#endif
} // namespace test

namespace test
{
namespace runtime_net_api_detail
{
#if defined(CONFIG_LWIP)
    constexpr std::uint16_t kEchoPort = 7u;
    constexpr std::uint32_t kPollMax  = 200u;

    struct netif    g_loopif{};
    struct tcp_pcb* g_listen_pcb    = nullptr;
    struct tcp_pcb* g_conn_pcb      = nullptr;
    volatile std::uint32_t g_echo_rx = 0u;
    volatile std::uint32_t g_echo_tx = 0u;

    err_t echo_recv(void* arg, struct tcp_pcb* tpcb, struct pbuf* p, err_t err) noexcept
    {
        (void)arg;
        (void)err;

        if (p == nullptr)
        {
            /* 对端关闭 */
            tcp_close(tpcb);
            g_conn_pcb = nullptr;
            return ERR_OK;
        }

        g_echo_rx += p->tot_len;

        /* 必须确认收到, 否则接收窗口不释放, NO_SYS=0 下会卡住对端 */
        tcp_recved(tpcb, p->tot_len);

        /* 只回写第一个 pbuf 段 (报文很小), 用 p->len 避免链式 pbuf 越界读 */
        if (tcp_write(tpcb, p->payload, p->len, TCP_WRITE_FLAG_COPY) == ERR_OK)
        {
            (void)tcp_output(tpcb);
            g_echo_tx += p->len;
        }

        (void)pbuf_free(p);
        return ERR_OK;
    }

    err_t echo_accept(void* arg, struct tcp_pcb* newpcb, err_t err) noexcept
    {
        (void)arg;
        (void)err;

        g_conn_pcb = newpcb;
        tcp_recv(newpcb, echo_recv);
        return ERR_OK;
    }

    /* netif_add 的 init 回调必须是 C linkage; 输出走 lwIP 的 loop_output */
    extern "C" err_t loopback_netif_init(struct netif* n);
    extern "C" err_t loopback_output(struct netif* n, struct pbuf* p, const ip4_addr_t* addr);

    extern "C" err_t loopback_netif_init(struct netif* n)
    {
        n->name[0] = 'l';
        n->name[1] = 'o';
        n->mtu     = 1500;
        n->flags |= NETIF_FLAG_LINK_UP;
        n->output = loopback_output;
        return ERR_OK;
    }

    extern "C" err_t loopback_output(struct netif* n, struct pbuf* p, const ip4_addr_t* addr)
    {
        (void)addr;
        return netif_loop_output(n, p);
    }

    /* NO_SYS=1: 定时器与 loopif 收包靠主循环推进;
     * NO_SYS=0: tcpip 线程自己推进, 主线程只让出 CPU。 */
    void net_pump(struct tcp_client_context* ctx) noexcept
    {
#if defined(CONFIG_SYS)
        sys_check_timeouts();
        (void)netif_poll(&g_loopif);

        if (ctx != nullptr)
            (void)tcp_client_poll_send(ctx);
#else
        (void)ctx;
        sys_msleep(1);
#endif
    }
#endif

    class RuntimeNetApiCase final : public TestCase
    {
    public:
        std::uint8_t id() const noexcept override { return 18u; }
        const char*  tag() const noexcept override { return "net-api"; }
        const char*  title() const noexcept override { return "TCP Client API + loopback echo"; }
        CaseGroup    group() const noexcept override { return CaseGroup::Runtime; }

        void run() override
        {
#if defined(CONFIG_LWIP) && defined(CONFIG_SYS)
            api_contract();
            loopback_echo();
#elif defined(CONFIG_LWIP)
            api_contract();
            loopback_echo();
#else
            check("net: lwIP disabled in this config, skipped", true);
#endif
        }

    private:
#if defined(CONFIG_LWIP)
        void api_contract()
        {
            static struct tcp_client_context ctx{};
            std::uint16_t             sent = 0u;
            std::uint16_t             got  = 0u;
            std::uint8_t              buf[8]{};

            tcp_client_options opt {};
            opt.host = "127.0.0.1";
            opt.port = 80u;

            check("net: null ctx rejected", tcp_client_start(nullptr, &opt) == ERR_ARG);
            check("net: null ip rejected",
                  tcp_client_start(&ctx, nullptr) == ERR_ARG);
            tcp_client_options opt_no_port {};
            opt_no_port.host = "127.0.0.1";
            opt_no_port.port = 0u;

            check("net: port 0 rejected",
                  tcp_client_start(&ctx, &opt_no_port) == ERR_ARG);
            tcp_client_options opt_bad_ip {};
            opt_bad_ip.host = "not-an-ip";
            opt_bad_ip.port = 80u;

            check("net: malformed ip rejected",
                  tcp_client_start(&ctx, &opt_bad_ip) == ERR_ARG);
            tcp_client_options opt_empty {};
            opt_empty.host = "";
            opt_empty.port = 80u;

            check("net: empty ip rejected", tcp_client_start(&ctx, &opt_empty) == ERR_ARG);

            check("net: send null ctx rejected", tcp_client_send(nullptr, buf, 1u, &sent) == ERR_ARG);
            check("net: read null ctx rejected", tcp_client_read(nullptr, buf, 1u, &got) == ERR_ARG);
            check("net: ctx idle before connect", ctx.is_connected == false);
        }

        void loopback_echo()
        {
            ip_addr_t ip{};

            IP4_ADDR(&ip, 127, 0, 0, 1);

#if defined(CONFIG_SYS)
            lwip_init();
#else
            static bool s_tcpip_inited = false;

            if (!s_tcpip_inited)
            {
                tcpip_init(nullptr, nullptr); /* 内部完成 lwip_init */
                s_tcpip_inited = true;
            }
#endif

            ip_addr_t mask{};
            ip_addr_t gw{};
            IP4_ADDR(&mask, 255, 0, 0, 0);
            IP4_ADDR(&gw, 127, 0, 0, 1);

            struct netif* n = netif_add(&g_loopif, &ip, &mask, &gw, nullptr,
                                        loopback_netif_init, ip_input);
            check("net: loopif added", n == &g_loopif);
            if (n == nullptr)
                return;

            netif_set_up(&g_loopif);
            netif_set_link_up(&g_loopif);

            /* echo server: 127.0.0.1:7 */
            g_listen_pcb = tcp_new();
            check("net: server pcb allocated", g_listen_pcb != nullptr);
            if (g_listen_pcb == nullptr)
                return;

            check("net: server bind", tcp_bind(g_listen_pcb, &ip, kEchoPort) == ERR_OK);

            g_listen_pcb = tcp_listen(g_listen_pcb);
            check("net: server listening", g_listen_pcb != nullptr);
            if (g_listen_pcb == nullptr)
                return;

            tcp_accept(g_listen_pcb, echo_accept);

#if !defined(CONFIG_SYS)
            UNLOCK_TCPIP_CORE();
#endif

            /* 客户端连接 127.0.0.1:7 (context 含 2KB+ FIFO, 放静态区避免爆任务栈) */
            static struct tcp_client_context ctx{};
            g_echo_rx = 0u;
            g_echo_tx = 0u;

            tcp_client_options opt {};
            opt.host = "127.0.0.1";
            opt.port = kEchoPort;

            check("net: client connect initiated",
                  tcp_client_start(&ctx, &opt) == ERR_OK);

            for (std::uint32_t i = 0u; (i < kPollMax) && (ctx.is_connected == false); ++i)
            {
                net_pump(&ctx);
            }
            check("net: client connected", ctx.is_connected == true);
            if (ctx.is_connected == false)
                return;

            /* 发送并等待 echo 回来 */
            const char*   msg  = "hello-lo";
            std::uint16_t sent = 0u;
            check("net: client send",
                  tcp_client_send(&ctx, msg, 8u, &sent) == ERR_OK && sent == 8u);

            for (std::uint32_t i = 0u; (i < kPollMax) && (g_echo_rx < 8u); ++i)
            {
                net_pump(&ctx);
            }
            check_eq("net: server received 8 bytes", g_echo_rx, 8u);
            check_eq("net: server echoed 8 bytes", g_echo_tx, 8u);

            /* 客户端读回 */
            std::uint8_t  buf[16]{};
            std::uint16_t got = 0u;

            for (std::uint32_t i = 0u; (i < kPollMax) && (got == 0u); ++i)
            {
                net_pump(&ctx);
                (void)tcp_client_read(&ctx, buf, sizeof(buf), &got);
            }
            check_eq("net: client read 8 bytes", got, 8u);

            bool same = (got == 8u) && (std::memcmp(buf, msg, 8u) == 0);
            check("net: echo payload matches", same);

            /* 收尾: 断连 + 关监听, 避免影响后续用例 */
            tcp_client_stop(&ctx);

            if (g_conn_pcb != nullptr)
            {
                tcp_close(g_conn_pcb);
                g_conn_pcb = nullptr;
            }
            if (g_listen_pcb != nullptr)
            {
                tcp_close(g_listen_pcb);
                g_listen_pcb = nullptr;
            }

            check("net: teardown clean", ctx.is_connected == false);
        }
#endif
    };
} // namespace runtime_net_api_detail
} // namespace test

namespace test
{
    TestCase& runtime_backend_task_case() noexcept
    {
        static runtime_backend_task_detail::RuntimeBackendTaskCase s_case;
        return s_case;
    }

    TestCase& runtime_coroutine_case() noexcept
    {
        static runtime_coroutine_detail::RuntimeCoroutineCase s_case;
        return s_case;
    }

    TestCase& runtime_event_bus_case() noexcept
    {
        static runtime_event_bus_detail::RuntimeEventBusCase s_case;
        return s_case;
    }

    TestCase& runtime_syscmd_case() noexcept
    {
        static runtime_syscmd_detail::RuntimeSysCmdCase s_case;
        return s_case;
    }

    TestCase& runtime_bottom_half_case() noexcept
    {
        static runtime_bottom_half_detail::RuntimeBottomHalfCase s_case;
        return s_case;
    }

    TestCase& runtime_net_api_case() noexcept
    {
        static runtime_net_api_detail::RuntimeNetApiCase s_case;
        return s_case;
    }
} // namespace test
