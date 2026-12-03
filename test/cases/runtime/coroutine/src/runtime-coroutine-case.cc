/**
 * @file runtime-coroutine-case.cc
 * @brief Phase 13: 裸机 xtask 时间轮多协程交错延时与侵入式信号量同步测试
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "runtime-coroutine-case.hh"

#include "config.h"

#if defined(CONFIG_OS_BARE) && !defined(CONFIG_XTASK_NONE) && !defined(CONFIG_XTASK_PREEMPT)
#include "xtask.h"
#endif

#include <cstdint>
#include <cstdio>

#if defined(CONFIG_OS_BARE) && !defined(CONFIG_XTASK_NONE) && !defined(CONFIG_XTASK_PREEMPT)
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
    volatile int g_a_runs  = 0;
    volatile int g_b_runs  = 0;

    /* 信号量与跨圈时间轮测试状态 */
    x_sem_t          g_bin_sem{};
    x_task           g_sem_waiter{};
    volatile mt_err_t g_sem_res_1   = -999;
    volatile mt_err_t g_sem_res_2   = -999;
    volatile int      g_sem_stage   = 0;
    volatile int      g_sem_entries = 0;

    /* 计数信号量 + 任务上下文 give 测试状态 */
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

        /* 阶段 1: 挂入等待链表 (超时 10 tick), 预期在第 3 tick 被 give_isr 提前唤醒 */
        g_sem_stage = 1;
        PT_SEM_WAIT(t, &g_bin_sem, 10U, &rc);
        g_sem_res_1 = rc;

        /* 阶段 2: 再次等待 (超时 4 tick), 无人 give, 预期由时间轮精确超时唤醒 */
        g_sem_stage = 2;
        PT_SEM_WAIT(t, &g_bin_sem, 4U, &rc);
        g_sem_res_2 = rc;

        /* 阶段 3: 验证时间轮跨圈延时 (> X_TICK_WHEEL=32) */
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
} // namespace
#endif

namespace test
{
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

            /* 首次 poll: 进入阶段 1 并挂入 sem.wait_list + 时间轮 */
            MINI_IGNORE_RESULT(x_task_run(&scheduler));
            check_eq("x_sem: parked in stage 1", static_cast<std::uint32_t>(g_sem_stage), 1u);
            check("x_sem: wait_list non-empty", !list_empty(&g_bin_sem.wait_list));

            /* 推进 2 tick 期间未超时也未 give: 零轮询不重入回调 */
            for (int i = 0; i < 2; ++i)
            {
                MINI_IGNORE_RESULT(x_scheduler_tick(&scheduler, 1u));
                MINI_IGNORE_RESULT(x_task_run(&scheduler));
            }
            check_eq("x_sem: zero polling while blocked", static_cast<std::uint32_t>(g_sem_entries), 1u);

            /* 模拟 ISR give: 直接唤醒等待者并取消时间轮超时, 信号量计数保持为 0 */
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

            /* 推进跨圈延时 (35 ticks > 32 slots): 第 34 tick 未醒, 第 35 tick 准时醒 */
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

        /* 计数信号量 (init/give/try_take/上限) + 任务上下文 give 唤醒 */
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

    TestCase& runtime_coroutine_case() noexcept
    {
        static RuntimeCoroutineCase s_case;
        return s_case;
    }
} // namespace test
