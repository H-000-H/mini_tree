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
    };

    TestCase& runtime_backend_task_case() noexcept
    {
        static RuntimeBackendTaskCase s_case;
        return s_case;
    }
} // namespace test
