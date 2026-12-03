/**
 * @file runtime-event-bus-case.cc
 * @brief Phase 14: 事件总线区间订阅 / 手动分发 / 队列满丢弃 / 封表
 * @note  只测 event_bus_* 这层产品级语义。底下的 mini_queue_* 属于内部可移植
 *        细节 (上层推荐直接用后端原生队列), 不在这里断言。
 * @note  用 event_bus_start_poll() 起 "手动推进" 模式: 不建分发任务, 由用例自己
 *        event_bus_poll(), 四个后端行为完全一致, 不存在抢占抖动
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "runtime-event-bus-case.hh"
#include "config.h"
#include "event_bus.h"

#include <cstdint>
#include <cstdio>

namespace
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
} // namespace

namespace test
{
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

            /* 框架启动时按后端默认方式起过总线 (RTOS 有分发任务)。本阶段要确定的
             * 时序, 所以接管过来: 停掉 → 重新初始化 → 切手动推进模式。 */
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
            /* 队列打满: 手动模式下没有别人抢, 能稳定复现 */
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

    TestCase& runtime_event_bus_case() noexcept
    {
        static RuntimeEventBusCase s_case;
        return s_case;
    }
} // namespace test
