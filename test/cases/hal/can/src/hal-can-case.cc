/**
 * @file hal-can-case.cc
 * @brief Phase 06: FDCAN HAL 位时序、过滤器、回环收发与双节点 CAN Hub 互通验证
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "hal-can-case.hh"
#include "hal_can.h"
#include "hw-spin.hh"

#include <cstdio>

namespace
{
    constexpr std::uintptr_t kFdcan1   = 0x4000A000u;
    constexpr std::uintptr_t kFdcan2   = 0x4000A400u;

    constexpr std::uint32_t kCccr      = 0x18u;
    constexpr std::uint32_t kTest      = 0x10u;
    constexpr std::uint32_t kNbtp      = 0x1Cu;
    constexpr std::uint32_t kRxgfc     = 0x80u;
    constexpr std::uint32_t kCccrInit  = 1u << 0;
    constexpr std::uint32_t kCccrCce   = 1u << 1;
    constexpr std::uint32_t kTestLbck  = 1u << 4;

    hal_can_bus_host g_host{};
    hal_can_dev      g_dev{};
    hal_can_bus_host g_host2{};
    hal_can_dev      g_dev2{};

    /**
     * @brief FDCAN1 配置/分区寄存器现场守卫
     * @note  本阶段会把回环关掉、重排消息 RAM 分区、切普通模式再关设备；can1_client
     *        在 Phase 09 走 VFS 用同一颗外设，且分区偏移是 probe 时缓存的，所以这里
     *        必须"进入时快照、退出时恢复"，否则 Phase 09 的回环收发静默失败。
     * @note  FDCAN 只有在 INIT=1 且 CCE=1 时才吃配置寄存器写入（TEST 也是配置类），
     *        所以恢复时要先把 CCCR 推进配置模式，写完再还原成快照值。
     * @note  只恢复配置类寄存器；状态类（RXF0S/TXFQS/IR/ECR/PSR…）不动。
     */
    struct FdcanCfgGuard
    {
        static constexpr std::uint32_t kRegs[] = {
            kTest, kCccr, kNbtp, kRxgfc, 0x84u /*SIDFC*/, 0x88u /*XIDFC*/,
            0x90u /*XIDAM*/, 0xA0u /*RXF0C*/, 0xBCu /*RXESC*/, 0xC0u /*TXBC*/,
            0xC8u /*TXESC*/,
        };
        static constexpr std::uint32_t kCount = sizeof(kRegs) / sizeof(kRegs[0]);

        std::uintptr_t base;
        std::uint32_t  snap[kCount];

        explicit FdcanCfgGuard(std::uintptr_t fdcan_base) noexcept
            : base(fdcan_base)
        {
            for (std::uint32_t i = 0; i < kCount; ++i)
                snap[i] = *test::mmio_reg(base, kRegs[i]);
        }

        ~FdcanCfgGuard() noexcept
        {
            std::uint32_t cccr_snap = 0u;
            std::uint32_t test_snap = 0u;
            for (std::uint32_t i = 0; i < kCount; ++i)
            {
                if (kRegs[i] == kCccr)
                    cccr_snap = snap[i];
                else if (kRegs[i] == kTest)
                    test_snap = snap[i];
            }

            *test::mmio_reg(base, kCccr) = cccr_snap | kCccrInit | kCccrCce;

            for (std::uint32_t i = 0; i < kCount; ++i)
            {
                if ((kRegs[i] == kTest) || (kRegs[i] == kCccr))
                    continue;
                *test::mmio_reg(base, kRegs[i]) = snap[i];
            }
            *test::mmio_reg(base, kTest) = test_snap;
            *test::mmio_reg(base, kCccr) = cccr_snap;
        }

        FdcanCfgGuard(const FdcanCfgGuard&)            = delete;
        FdcanCfgGuard& operator=(const FdcanCfgGuard&) = delete;
    };

    hal_can_pin_cfg make_pin(std::uintptr_t port, std::uint32_t pin, std::uint32_t af) noexcept
    {
        hal_can_pin_cfg p{};
        p.port        = port;
        p.pin         = static_cast<std::uint16_t>(pin);
        p.clk_bus     = 0x58024500u;
        p.af          = af;
        p.output_type = 0u;
        p.speed       = 3u;
        p.mode        = 2u;
        p.pull        = 0u;
        return p;
    }
} // namespace

namespace test
{
    class HalCanCase final : public TestCase
    {
    public:
        std::uint8_t id() const noexcept override { return 6u; }
        const char*  tag() const noexcept override { return "can"; }
        const char*  title() const noexcept override { return "FDCAN HAL"; }
        CaseGroup    group() const noexcept override { return CaseGroup::Hal; }

        void run() override
        {
            /* 退出时把 FDCAN1 的回环/分区还给 VFS（can1_client 还要用它） */
            FdcanCfgGuard guard(kFdcan1);

            bind();
            open();
            filters();
            state();
            loopback_tx_rx();
            two_nodes();
            close();
            guards();
        }

    private:
        void bind()
        {
            hal_can_bus_config cfg{};
            cfg.can       = kFdcan1;
            cfg.prescaler = 10u;
            cfg.sjw       = 4u;
            cfg.bs1       = 13u;
            cfg.bs2       = 2u;
            cfg.mode      = 1u;
            cfg.irqn      = -1;
            cfg.it_enable = 0u;
            cfg.tx        = make_pin(0x58020000u, (1u << 12), 9u);
            cfg.rx        = make_pin(0x58020000u, (1u << 11), 9u);

            check("bus_host_init OK", hal_can_bus_host_init(&g_host, 0, &cfg) == MINI_OK);
            check("CAN base cached", g_host.can == kFdcan1);
            check("initial bus_ready false", !g_host.bus_ready);
            check("null host rejected", hal_can_bus_host_init(nullptr, 0, &cfg) == MINI_ERR_INVAL);
            check("null cfg rejected", hal_can_bus_host_init(&g_host, 0, nullptr) == MINI_ERR_INVAL);
            check("re-init restores host", hal_can_bus_host_init(&g_host, 0, &cfg) == MINI_OK);

            check("dev_init OK", hal_can_dev_init(&g_dev, &g_host) == MINI_OK);
            check("ctlr bound", g_dev.ctlr == &g_host);
        }

        void open()
        {
            check("hw_open OK", hal_can_dev_hw_open(&g_dev) == MINI_OK);
            check("bus_ready set", g_host.bus_ready);
            check_eq("ref_count=1", static_cast<std::uint32_t>(g_host.ref_count), 1u);

            const std::uint32_t cccr = *mmio_reg(kFdcan1, kCccr);
            const std::uint32_t nbtp = *mmio_reg(kFdcan1, kNbtp);

            check("left INIT mode", (cccr & kCccrInit) == 0u);
            check("loopback bit enabled", (*mmio_reg(kFdcan1, kTest) & kTestLbck) != 0u);
            check("NBTP non-zero", nbtp != 0u);
            check_eq("SJW field written", (nbtp >> 25) & 0x7Fu, 3u);
            check("re-bind host config OK", hal_can_bus_host_init(&g_host, 0, &g_host.cfg) == MINI_OK);
        }

        void filters()
        {
            struct hal_can_filter_config filter{};
            filter.bank = 0u;
            filter.fifo = 0u;
            filter.id   = 0x123u;
            filter.mask = 0x7FFu;

            check("filter_config OK", hal_can_filter_config(&g_host, &filter) == MINI_OK);

            const std::uint32_t rxcfg = *mmio_reg(kFdcan1, kRxgfc);
            check("ANFS routes to FIFO0", ((rxcfg >> 4) & 3u) == 0u);
            check("ANFE routes to FIFO0", ((rxcfg >> 2) & 3u) == 0u);
            check("null host filter rejected", hal_can_filter_config(nullptr, &filter) == MINI_ERR_INVAL);
            check("null filter rejected", hal_can_filter_config(&g_host, nullptr) == MINI_ERR_INVAL);
        }

        void state()
        {
            std::uint32_t st = 0u;
            check("get_state OK", hal_can_get_state(&g_host, &st) == MINI_OK);
            check("no error counters set", ((st >> 8) & 0xFFu) == 0u);
            check("null state out rejected", hal_can_get_state(&g_host, nullptr) == MINI_ERR_INVAL);
        }

        void loopback_tx_rx()
        {
            can_frame tx{};
            can_frame rx{};

            tx.can_id  = 0x123u;
            tx.can_dlc = 4u;
            tx.data[0] = 0xAAu;
            tx.data[1] = 0x55u;
            tx.data[2] = 0x12u;
            tx.data[3] = 0x34u;

            check("TX standard frame", hal_can_transmit(&g_dev, &tx, 20u) == MINI_OK);
            check("RX loopback frame", hal_can_receive(&g_dev, &rx, 0u, 20u) == MINI_OK);
            check_eq("standard ID match", rx.can_id, 0x123u);
            check_eq("standard DLC match", static_cast<std::uint32_t>(rx.can_dlc), 4u);
            check("standard payload match",
                  (rx.data[0] == 0xAAu) && (rx.data[1] == 0x55u) &&
                      (rx.data[2] == 0x12u) && (rx.data[3] == 0x34u));

            tx.can_id  = 0x1ABCDEFFu | CAN_EFF_FLAG;
            tx.can_dlc = 8u;
            for (std::uint32_t i = 0u; i < 8u; ++i)
                tx.data[i] = static_cast<std::uint8_t>(i + 1u);

            check("TX extended frame", hal_can_transmit(&g_dev, &tx, 20u) == MINI_OK);
            check("RX extended frame", hal_can_receive(&g_dev, &rx, 0u, 20u) == MINI_OK);
            check("extended ID preserved", (rx.can_id & 0x1FFFFFFFu) == 0x1ABCDEFFu);
            check("EFF flag preserved", (rx.can_id & CAN_EFF_FLAG) != 0u);
            check_eq("extended DLC=8", static_cast<std::uint32_t>(rx.can_dlc), 8u);
            check("extended payload intact", (rx.data[0] == 1u) && (rx.data[7] == 8u));

            check("empty FIFO timeout", hal_can_receive(&g_dev, &rx, 0u, 1u) == MINI_ERR_TIMEOUT);
            check("zero-timeout empty returns AGAIN", hal_can_receive(&g_dev, &rx, 0u, 0u) == MINI_ERR_AGAIN);

            can_frame bad = tx;
            bad.can_dlc   = 15u;
            check("invalid DLC rejected", hal_can_transmit(&g_dev, &bad, 5u) == MINI_ERR_INVAL);
            check("invalid FIFO index rejected", hal_can_receive(&g_dev, &rx, 5u, 5u) == MINI_ERR_INVAL);
            check("FIFO1 unsupported", hal_can_receive(&g_dev, &rx, 1u, 5u) == MINI_ERR_NOTSUPP);
            check("null TX frame rejected", hal_can_transmit(&g_dev, nullptr, 5u) == MINI_ERR_INVAL);
        }

        void two_nodes()
        {
            hal_can_bus_config cfg1 = g_host.cfg;
            hal_can_bus_config cfg2 = g_host.cfg;
            can_frame          tx{};
            can_frame          rx{};

            MINI_IGNORE_RESULT(hal_can_dev_hw_close(&g_dev));
            cfg1.mode = 0u;
            check("FDCAN1 re-open normal mode",
                  (hal_can_bus_host_init(&g_host, 0, &cfg1) == MINI_OK) &&
                      (hal_can_dev_init(&g_dev, &g_host) == MINI_OK) &&
                      (hal_can_dev_hw_open(&g_dev) == MINI_OK));

            cfg2.can  = kFdcan2;
            cfg2.mode = 0u;
            check("FDCAN2 init",
                  (hal_can_bus_host_init(&g_host2, 1, &cfg2) == MINI_OK) &&
                      (hal_can_dev_init(&g_dev2, &g_host2) == MINI_OK));
            check("FDCAN2 open", hal_can_dev_hw_open(&g_dev2) == MINI_OK);

            check("disjoint message RAM slices",
                  (*mmio_reg(kFdcan1, 0xA0u) & 0xFFFCu) != (*mmio_reg(kFdcan2, 0xA0u) & 0xFFFCu));

            tx.can_id  = 0x321u;
            tx.can_dlc = 8u;
            for (std::uint32_t i = 0u; i < 8u; ++i)
                tx.data[i] = static_cast<std::uint8_t>(0x10u + i);

            check("FDCAN1 -> Hub TX", hal_can_transmit(&g_dev, &tx, 20u) == MINI_OK);
            check("FDCAN2 <- Hub RX", hal_can_receive(&g_dev2, &rx, 0u, 20u) == MINI_OK);
            check_eq("cross-node ID=0x321", rx.can_id, 0x321u);
            check_eq("cross-node DLC=8", static_cast<std::uint32_t>(rx.can_dlc), 8u);
            check("cross-node payload match", (rx.data[0] == 0x10u) && (rx.data[7] == 0x17u));
            check("sender does not self-receive", hal_can_receive(&g_dev, &rx, 0u, 5u) == MINI_ERR_TIMEOUT);

            tx.can_id  = 0x055u;
            tx.can_dlc = 2u;
            tx.data[0] = 0xDEu;
            tx.data[1] = 0xADu;

            check("FDCAN2 -> Hub TX", hal_can_transmit(&g_dev2, &tx, 20u) == MINI_OK);
            check("FDCAN1 <- Hub RX", hal_can_receive(&g_dev, &rx, 0u, 20u) == MINI_OK);
            check_eq("reverse ID=0x055", rx.can_id, 0x055u);
            check("reverse payload match", (rx.data[0] == 0xDEu) && (rx.data[1] == 0xADu));

            MINI_IGNORE_RESULT(hal_can_dev_hw_close(&g_dev2));
            MINI_IGNORE_RESULT(hal_can_dev_hw_close(&g_dev));
        }

        void close()
        {
            check("hw_close OK", hal_can_dev_hw_close(&g_dev) == MINI_OK);
            check("returned to INIT mode", (*mmio_reg(kFdcan1, kCccr) & kCccrInit) != 0u);
            check("bus_host_deinit OK", hal_can_bus_host_deinit(&g_host) == MINI_OK);
            check("bus_ready cleared", !g_host.bus_ready);
        }

        void guards()
        {
            check("null hw_open rejected", hal_can_dev_hw_open(nullptr) == MINI_ERR_INVAL);
            check("null hw_close rejected", hal_can_dev_hw_close(nullptr) == MINI_ERR_INVAL);
            check("null dev_init rejected", hal_can_dev_init(nullptr, &g_host) == MINI_ERR_INVAL);
            check("null dev_deinit rejected", hal_can_dev_deinit(nullptr) == MINI_ERR_INVAL);
            check("null bus deinit rejected", hal_can_bus_host_deinit(nullptr) == MINI_ERR_INVAL);
        }
    };

    TestCase& hal_can_case() noexcept
    {
        static HalCanCase s_case;
        return s_case;
    }
} // namespace test
