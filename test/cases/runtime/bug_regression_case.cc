/**
 * @file bug_regression_case.cc
 * @brief Bug 回归用例 (mini_slot_init 越界写 / 裸机多队列位图 / event_bus 停止重入)
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "runtime_cases.hh"

#include "config.h"
#include "event_bus.h"
#include "mini_backend.h"
#include "mini_slot.h"

#include <cstdint>

namespace test
{
namespace bug_regression_detail
{
    struct SlotGuardBuf
    {
        volatile uint8_t bitmap[2]; /* 10 slots -> (10 + 7) / 8 = 2 bytes */
        uint8_t          canary[4];
    };

    class BugRegressionCase final : public TestCase
    {
    public:
        std::uint8_t     id() const noexcept override { return 21u; }
        const char*      tag() const noexcept override { return "bug-regress"; }
        const char*      title() const noexcept override { return "Core Bug Regressions"; }
        CaseGroup        group() const noexcept override { return CaseGroup::Runtime; }

    protected:
        void run() override
        {
            /* 1. mini_slot_init 按位图字节数清零, 不越界踩踏尾部哨兵 */
            SlotGuardBuf guard{};
            for (std::uint8_t& c : guard.canary)
                c = 0xA5u;

            mini_slot_t pool{};
            check("slot_init 10-slot bitmap OK", mini_slot_init(&pool, guard.bitmap, 10u) == MINI_OK);
            bool canary_intact = true;
            for (std::uint8_t c : guard.canary)
            {
                if (c != 0xA5u)
                    canary_intact = false;
            }
            check("slot_init does not overflow bitmap", canary_intact);

            int claimed[10]{};
            bool claim_ok = true;
            for (int i = 0; i < 10; ++i)
            {
                claimed[i] = mini_slot_claim(&pool);
                if (claimed[i] != i || !mini_slot_is_used(&pool, i))
                    claim_ok = false;
            }
            check("slot_claim/is_used 0..9 OK", claim_ok);
            check("slot_claim full returns <0", mini_slot_claim(&pool) < 0);
            check("slot_release 9 OK", mini_slot_release(&pool, 9) == MINI_OK);
            check("slot_is_used 9 cleared", !mini_slot_is_used(&pool, 9));

            /* 2. 先释放 event_bus 占用的唯一池槽, 再验证裸机队列创建/收发/释放 */
            event_bus_stop();

#if defined(CONFIG_OS_BARE)
            mini_queue_t* q1 = mini_queue_create(4u, sizeof(std::uint32_t));
            check("bare queue q1 create OK", q1 != nullptr);
            if (q1 != nullptr)
            {
                const std::uint32_t tx1 = 0x11223344u;
                std::uint32_t       rx1 = 0u;
                check("bare queue q1 send OK", mini_queue_send(q1, &tx1, 0u));
                check("bare queue q1 receive OK", mini_queue_receive(q1, &rx1, 0u));
                check_eq("bare queue q1 payload match", rx1, tx1);
            }
#if defined(CONFIG_OS_BARE_MAX_QUEUES) && (CONFIG_OS_BARE_MAX_QUEUES >= 1)
            mini_queue_t* q2 = mini_queue_create(4u, sizeof(std::uint32_t));
            check("bare multi-queue create q2 OK", q2 != nullptr);
            if (q2 != nullptr)
            {
                const std::uint32_t tx2 = 0x12345678u;
                std::uint32_t       rx2 = 0u;
                check("bare queue q2 send OK", mini_queue_send(q2, &tx2, 0u));
                check("bare queue q2 receive OK", mini_queue_receive(q2, &rx2, 0u));
                check_eq("bare queue q2 payload match", rx2, tx2);
            }
            mini_queue_delete(q2);
#endif
            mini_queue_delete(q1);
#endif

            /* 3. event_bus_stop 后可干净重初始化与手动 poll */
            check("event_bus re-init after stop OK", event_bus_init() == MINI_OK);
            check("event_bus start_poll OK", event_bus_start_poll() == MINI_OK);
            check("event_bus post after re-init OK",
                  event_bus_post(EVENT_USER_BASE + 1u, 0x55u) == MINI_OK);
            check("event_bus poll drains posted event", event_bus_poll() >= 1u);
            event_bus_stop();
        }
    };
} // namespace bug_regression_detail

    TestCase& runtime_bug_regression_case() noexcept
    {
        static bug_regression_detail::BugRegressionCase s_case;
        return s_case;
    }
} // namespace test
