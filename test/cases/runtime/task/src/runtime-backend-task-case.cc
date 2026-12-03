/**
 * @file runtime-backend-task-case.cc
 * @brief Phase 12: 各后端**原生**任务 API 的可调度性验证
 * @note  刻意不走 core/include/mini_backend.h —— 那层只是仓内可移植细节，上层推荐
 *        直接用后端自己的接口。每个后端用各自的原生 API 建一个任务、让它跑起来改
 *        一个计数，再验证调度真的发生：
 *        - 裸机: xtask 周期任务 (xscheduler_task_create + 主循环推 tick)
 *        - FreeRTOS: xTaskCreate + vTaskDelay
 *        - RT-Thread: rt_thread_create + rt_thread_mdelay
 *        - mini-os: mini_os_thread_create + mini_os_thread_delay_ms
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "runtime-backend-task-case.hh"
#include "config.h"
#if defined(CONFIG_BOTTOM_HALF) && !(defined(CONFIG_OS_BARE) && defined(CONFIG_XTASK_NONE))
#include "interrupt.h"
#endif
#include "status.h"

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

#include <cstdint>
#include <cstdio>

namespace
{
    constexpr std::uint32_t kWaitMs    = 100u;
    constexpr std::uint32_t kStackSize = 1024u;
    constexpr std::uint32_t kTicks     = 8u;
    constexpr std::uint32_t kPollMs    = 5u;

    volatile std::uint32_t g_runs = 0u; /* 任务体被执行了多少次 */
    volatile std::uint32_t g_done = 0u; /* 任务确实跑到了收尾 */

#if defined(CONFIG_BOTTOM_HALF) && !(defined(CONFIG_OS_BARE) && defined(CONFIG_XTASK_NONE))
    int                  g_bh_order[16]{};
    int                  g_bh_order_len   = 0;
    bottom_half_node_t   g_bh_n_low1{};
    bottom_half_node_t   g_bh_n_low2{};
    bottom_half_node_t   g_bh_n_low3{};
    bottom_half_node_t   g_bh_n_self{};
    bottom_half_node_t   g_bh_n_mid{};
    bottom_half_node_t   g_bh_n_top{};
    bottom_half_handle_t g_bh_h_low1      = nullptr;
    bottom_half_handle_t g_bh_h_low2      = nullptr;
    bottom_half_handle_t g_bh_h_low3      = nullptr;
    bottom_half_handle_t g_bh_h_self      = nullptr;
    bottom_half_handle_t g_bh_h_mid       = nullptr;
    bottom_half_handle_t g_bh_h_top       = nullptr;
    bool                 g_bh_retriggered = false;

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

        /* 在 bh_worker 执行期间一次性触发:
         * - 同级 (prio=0) 连续 3 个节点 low1 -> low2 -> low3 (验证同级链表严格 FIFO)
         * - 自身 (prio=1) 补跑 RERUN
         * - 中优 (prio=4) 与 最高优 (prio=7, 含重复去重)
         * 返回后预期顺序: 7 -> 4 -> 10(自身补跑, prio=1) -> 1 -> 2 -> 3 (同级 FIFO) */
        if (!g_bh_retriggered)
        {
            g_bh_retriggered = true;
            MINI_IGNORE_RESULT(interrupt_bottom_half_submit(g_bh_h_low1));
            MINI_IGNORE_RESULT(interrupt_bottom_half_submit(g_bh_h_low1));
            MINI_IGNORE_RESULT(interrupt_bottom_half_submit(g_bh_h_low2));
            MINI_IGNORE_RESULT(interrupt_bottom_half_submit(g_bh_h_low3));
            MINI_IGNORE_RESULT(interrupt_bottom_half_submit(g_bh_h_self));
            MINI_IGNORE_RESULT(interrupt_bottom_half_submit(g_bh_h_mid));
            MINI_IGNORE_RESULT(interrupt_bottom_half_submit(g_bh_h_top));
            MINI_IGNORE_RESULT(interrupt_bottom_half_submit(g_bh_h_top));
        }
    }
#endif

#if defined(CONFIG_OS_BARE) && !defined(CONFIG_XTASK_NONE)
    x_task g_task{};

    /* 裸机：普通周期回调任务（不是 protothread），不推 tick 就不会被调 */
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
        /* FreeRTOS 的任务函数不能 return：必须自己删掉自己 */
        vTaskDelete(nullptr);
#endif
    }
#endif
} // namespace

namespace test
{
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
            /* XTASK_NONE 等无调度器配置：本阶段没有可断言的原生任务语义 */
            check("task: no native scheduler in this config, skipped", true);
#endif

#if defined(CONFIG_BOTTOM_HALF) && !(defined(CONFIG_OS_BARE) && defined(CONFIG_XTASK_NONE))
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
        /**
         * @brief 裸机原生：xtask 周期任务
         * @note  "不喂 tick 就不会跑"本身就是"调度由 xtask 驱动"的证据
         */
        void bare_xtask()
        {
#if defined(CONFIG_XTASK_PREEMPT)
            /* 抢占式: 任务池自分配, period=1 → 每 tick 到期一次, priority 越大越优先。
             * 注意 x_scheduler_poll() 每次只运行最高优先级的**一个**就绪任务,
             * 而系统里还有 bottom-half worker 等高优任务, 所以每个 tick 后要多
             * poll 几次把就绪队列排空, 不能假设一次 poll 就轮到本任务。 */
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

            /* TCB 是静态的，不摘链后续阶段还会被调度到 */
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

            /* 轮询等它跑完：单次长延时会让高优先级的主任务在"写完计数、还没写标志"
             * 之间抢回去，读到一个半成品状态 */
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
#if defined(CONFIG_BOTTOM_HALF) && !(defined(CONFIG_OS_BARE) && defined(CONFIG_XTASK_NONE))
        void verify_bottom_half()
        {
            bottom_half_node_t unbound{};
            check("bh: null handle rejected", interrupt_bottom_half_submit(nullptr) == MINI_ERR_INVAL);
            check("bh: unbound handle rejected",
                  interrupt_bottom_half_submit(&unbound.tok) == MINI_ERR_INVAL);

            g_bh_h_low1 = interrupt_bottom_half_bind_default(&g_bh_n_low1, bh_record_cb, reinterpret_cast<void*>(1));
            g_bh_h_low2 = interrupt_bottom_half_bind_default(&g_bh_n_low2, bh_record_cb, reinterpret_cast<void*>(2));
            g_bh_h_low3 = interrupt_bottom_half_bind_default(&g_bh_n_low3, bh_record_cb, reinterpret_cast<void*>(3));
            g_bh_h_self = interrupt_bottom_half_bind(&g_bh_n_self, bh_burst_cb, nullptr, 1u);
            g_bh_h_mid  = interrupt_bottom_half_bind(&g_bh_n_mid, bh_record_cb, reinterpret_cast<void*>(4), 4u);
            g_bh_h_top  = interrupt_bottom_half_bind(
                &g_bh_n_top, bh_record_cb, reinterpret_cast<void*>(7),
                static_cast<std::uint8_t>(BOTTOM_HALF_PRIO_HIGHEST));

            check("bh: bind handles valid",
                  g_bh_h_low1 != nullptr && g_bh_h_low2 != nullptr && g_bh_h_low3 != nullptr &&
                      g_bh_h_self != nullptr && g_bh_h_mid != nullptr && g_bh_h_top != nullptr);

            g_bh_order_len   = 0;
            g_bh_retriggered = false;

#if defined(CONFIG_OS_BARE)
            x_scheduler_poll();
#endif
            check("bh: submit starter OK", interrupt_bottom_half_submit(g_bh_h_self) == MINI_OK);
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

    TestCase& runtime_backend_task_case() noexcept
    {
        static RuntimeBackendTaskCase s_case;
        return s_case;
    }
} // namespace test
