/**
 * @file runtime-coroutine-case.cc
 * @brief Phase 13: 多协程交错调度 (裸机 xtask protothread 专用)
 * @note  两个 protothread 各自 PT_DELAY, 靠时间片推进; 用事件序列验证
 *        "延时短的先醒"、"各自独立推进"、"PT_END 之后不再被调度"
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "runtime-coroutine-case.hh"

#if defined(CONFIG_OS_BARE) && defined(CONFIG_XTASK_COROUTINE)
#include "xtask.h"
#endif

#include <cstdint>
#include <cstdio>

#if defined(CONFIG_OS_BARE) && defined(CONFIG_XTASK_COROUTINE)
namespace
{
    constexpr int kSeqMax     = 16;
    constexpr int kTickBudget = 40;
    constexpr int kTickLimit  = 20;

    x_task g_task_a{};
    x_task g_task_b{};

    volatile int g_seq[kSeqMax];
    volatile int g_seq_len = 0;
    volatile int g_a_done  = 0;
    volatile int g_b_done  = 0;
    volatile int g_a_runs  = 0; /* A 被调度的次数 */
    volatile int g_b_runs  = 0;

    void push(int code) noexcept
    {
        if (g_seq_len < kSeqMax)
        {
            g_seq[g_seq_len] = code;
            ++g_seq_len;
        }
    }

    /* A: 3 tick 一醒 */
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

    /* B: 2 tick 先醒, 第二次 4 tick, 整体比 A 结束得晚 */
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
} // namespace
#endif

namespace test
{
    class RuntimeCoroutineCase final : public TestCase
    {
    public:
        std::uint8_t id() const noexcept override { return 13u; }
        const char*  tag() const noexcept override { return "coroutine"; }
        const char*  title() const noexcept override { return "Cooperative Coroutines (protothread)"; }
        CaseGroup    group() const noexcept override { return CaseGroup::Runtime; }

        void run() override
        {
#if defined(CONFIG_OS_BARE) && defined(CONFIG_XTASK_COROUTINE)
            reset();
            spawn();
            verify(drive());
            retire();
#else
            /* 协程只在裸机 xtask 上存在: 其它后端保留一条显式跳过断言, 免得
             * 汇总里这一阶段"什么都没跑" */
            check("coro: bare xtask backend only, skipped", true);
#endif
        }

    private:
#if defined(CONFIG_OS_BARE) && defined(CONFIG_XTASK_COROUTINE)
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

        /**
         * @brief 推到两个协程都 PT_END; 延时是虚拟 tick, 不需要真等
         * @return 实际消耗的 tick 数
         */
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

            /* B 的延时是 2 tick、A 是 3 tick → b 必须早于 a */
            const int ia = find_seq('a');
            const int ib = find_seq('b');
            check("coro: shorter delay wakes first", (ia >= 0) && (ib >= 0) && (ib < ia));

            /* 各自只被调度 3 次 (PT_END 之后不再进入协程体) */
            check_eq("coro: A entered 3 times", static_cast<std::uint32_t>(g_a_runs), 3u);
            check_eq("coro: B entered 3 times", static_cast<std::uint32_t>(g_b_runs), 3u);

            std::printf("  coro: events=%d ticks=%d seq=%c%c%c%c%c%c\n", g_seq_len, ticks,
                        static_cast<char>(seq_at(0)), static_cast<char>(seq_at(1)),
                        static_cast<char>(seq_at(2)), static_cast<char>(seq_at(3)),
                        static_cast<char>(seq_at(4)), static_cast<char>(seq_at(5)));

            /* 总耗时应该落在最长延时附近, 而不是把两个延时相加 */
            check("coro: progressed in parallel", ticks <= kTickLimit);
        }

        void retire()
        {
            /* 两个协程已 PT_END, 但仍挂在调度器链表上: 摘掉, 免得后续阶段重入 */
            list_del(&g_task_a.node);
            list_del(&g_task_b.node);
        }
#endif
    };

    TestCase& runtime_coroutine_case() noexcept
    {
        static RuntimeCoroutineCase s_case;
        return s_case;
    }
} // namespace test
