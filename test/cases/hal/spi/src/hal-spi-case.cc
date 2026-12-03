/**
 * @file hal-spi-case.cc
 * @brief Phase 03: SPI HAL 主从数据交换、动态重配与边界守卫验证
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "hal-spi-case.hh"
#include "hal_spi.h"
#include "hw-spin.hh"

#include <cstdio>

namespace
{
    constexpr std::uintptr_t kSpi4       = 0x40013400u;
    constexpr std::uintptr_t kGpioB      = 0x58020400u;
    constexpr std::uintptr_t kRccAhb4enr = 0x58024500u;

    constexpr std::uint32_t kCr1        = 0x00u;
    constexpr std::uint32_t kCr2        = 0x04u;
    constexpr std::uint32_t kCfg1       = 0x08u;
    constexpr std::uint32_t kCfg2       = 0x0Cu;
    constexpr std::uint32_t kCr1Spe     = 1u << 0;
    constexpr std::uint32_t kCfg2Master = 1u << 22;
    constexpr std::uint32_t kCfg2Lsb    = 1u << 23;
    constexpr std::uint32_t kCsPin      = 1u << 12;

    hal_spi_bus_host g_host{};
    hal_spi_dev      g_dev{};

    /**
     * @brief SPI4 寄存器现场守卫
     * @note  本阶段会改帧格式、最后还要清 SPE 并 deinit 总线；SPI4 是 VFS 里
     *        spi4_client 在用的同一颗外设，而 VFS 的 open 只在首次打开时初始化
     *        硬件（bus_ready 是 probe 时置起的），硬件被关掉它不会自己再开。
     *        这里按"进入时快照、退出时恢复"处理，别把现场带给 Phase 09。
     */
    struct Spi4RegGuard
    {
        static constexpr std::uint32_t kRegs[] = { kCr1, kCr2, kCfg1, kCfg2 };
        static constexpr std::uint32_t kCount  = sizeof(kRegs) / sizeof(kRegs[0]);

        std::uint32_t snap[kCount];

        Spi4RegGuard() noexcept
        {
            for (std::uint32_t i = 0; i < kCount; ++i)
                snap[i] = *test::mmio_reg(kSpi4, kRegs[i]);
        }

        ~Spi4RegGuard() noexcept
        {
            for (std::uint32_t i = 0; i < kCount; ++i)
                *test::mmio_reg(kSpi4, kRegs[i]) = snap[i];
        }

        Spi4RegGuard(const Spi4RegGuard&)            = delete;
        Spi4RegGuard& operator=(const Spi4RegGuard&) = delete;
    };

    hal_spi_pin_cfg make_pin(std::uintptr_t port, std::uint32_t pin, std::uint32_t af) noexcept
    {
        hal_spi_pin_cfg p{};
        p.port        = port;
        p.pin         = static_cast<std::uint16_t>(pin);
        p.clk_bus     = kRccAhb4enr;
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
    class HalSpiCase final : public TestCase
    {
    public:
        std::uint8_t id() const noexcept override { return 3u; }
        const char*  tag() const noexcept override { return "spi"; }
        const char*  title() const noexcept override { return "SPI HAL"; }
        CaseGroup    group() const noexcept override { return CaseGroup::Hal; }

        void run() override
        {
            /* 退出时把 SPI4 现场还给 VFS（spi4_client 还要用它） */
            Spi4RegGuard guard;

            bus_init();
            dev_open();
            with_slave();
            transfer();
            reconfig();
            unsupported();
            close();
            guards();
        }

    private:
        void bus_init()
        {
            hal_spi_bus_config cfg{};
            cfg.spi             = kSpi4;
            cfg.irqn            = -1;
            cfg.it_enable       = 0u;
            cfg.max_transfer_sz = 64u;
            cfg.bus_role        = 0u;
            cfg.mosi            = make_pin(kGpioB, (1u << 15), 5u);
            cfg.miso            = make_pin(kGpioB, (1u << 14), 5u);
            cfg.sclk            = make_pin(kGpioB, (1u << 13), 5u);

            check("bus_host_init returns OK", hal_spi_bus_host_init(&g_host, 0, &cfg) == MINI_OK);
            check("SPI base cached", g_host.spi == kSpi4);
            check("initial bus_ready false", !g_host.bus_ready);
            check("null host rejected", hal_spi_bus_host_init(nullptr, 0, &cfg) == MINI_ERR_INVAL);
            check("null cfg rejected", hal_spi_bus_host_init(&g_host, 0, nullptr) == MINI_ERR_INVAL);
            check("re-init restores host", hal_spi_bus_host_init(&g_host, 0, &cfg) == MINI_OK);
        }

        void dev_open()
        {
            hal_spi_device_config dcfg{};
            dcfg.mode           = 0;
            dcfg.clock_speed_hz = 1000000u;
            dcfg.cs_port        = kGpioB;
            dcfg.cs_pin         = static_cast<std::int32_t>(kCsPin);
            dcfg.data_width     = 0u;
            dcfg.nss            = 0u;
            dcfg.bit_order      = 0u;

            check("dev_init returns OK", hal_spi_dev_init(&g_dev, &g_host, &dcfg) == MINI_OK);
            check("null dev rejected", hal_spi_dev_init(nullptr, &g_host, &dcfg) == MINI_ERR_INVAL);
            check("null dcfg rejected", hal_spi_dev_init(&g_dev, &g_host, nullptr) == MINI_ERR_INVAL);

            check("dev_hw_open returns OK", hal_spi_dev_hw_open(&g_dev) == MINI_OK);
            check("bus_ready set", g_host.bus_ready);
            check("hw_inited set", g_host.hw_inited);
            check_eq("ref_count=1", static_cast<std::uint32_t>(g_host.ref_count), 1u);
            check("CR1 SPE enabled", (*mmio_reg(kSpi4, kCr1) & kCr1Spe) != 0u);
            check_eq("CFG1 8-bit width", *mmio_reg(kSpi4, kCfg1) & 0x1Fu, 7u);
            check("CFG2 master bit set", (*mmio_reg(kSpi4, kCfg2) & kCfg2Master) != 0u);
            check("CS idle high", (*mmio_reg(kGpioB, 0x14u) & kCsPin) != 0u);
            check("MOSI pin in AF mode", ((*mmio_reg(kGpioB, 0x00u) >> 30) & 3u) == 2u);
        }

        void with_slave()
        {
            const std::uint8_t tx[4] = { 0x01u, 0x02u, 0x03u, 0x04u };
            std::uint8_t       rx[4] = { 0xEEu, 0xEEu, 0xEEu, 0xEEu };

            check("master-slave exchange OK", hal_spi_sync(&g_dev, tx, rx, sizeof(tx), 5u, 0u) == MINI_OK);
            std::printf("  spi: slave RX %02x %02x %02x %02x\n", rx[0], rx[1], rx[2], rx[3]);
            check("slave queued bytes match",
                  (rx[0] == 0xA5u) && (rx[1] == 0x5Au) && (rx[2] == 0x3Cu) && (rx[3] == 0x99u));
        }

        void transfer()
        {
            const std::uint8_t tx[4] = { 0x9Fu, 0x01u, 0x02u, 0x03u };
            std::uint8_t       rx[4] = { 0xAAu, 0xAAu, 0xAAu, 0xAAu };

            check("4-byte sync transfer OK", hal_spi_sync(&g_dev, tx, rx, sizeof(tx), 5u, 0u) == MINI_OK);
            check_eq("CR2 TSIZE=3", *mmio_reg(kSpi4, kCr2) & 0xFFFFu, 3u);
            check("CS released high", (*mmio_reg(kGpioB, 0x14u) & kCsPin) != 0u);
            check("empty slave returns 0x00",
                  (rx[0] == 0x00u) && (rx[1] == 0x00u) && (rx[2] == 0x00u) && (rx[3] == 0x00u));

            check("zero-length rejected", hal_spi_sync(&g_dev, tx, rx, 0u, 5u, 0u) == MINI_ERR_INVAL);
            check("null dev rejected", hal_spi_sync(nullptr, tx, rx, 1u, 5u, 0u) == MINI_ERR_INVAL);
            check("TX-only transfer OK", hal_spi_sync(&g_dev, tx, nullptr, 2u, 5u, 0u) == MINI_OK);
            check("RX-only transfer OK", hal_spi_sync(&g_dev, nullptr, rx, 2u, 5u, 0u) == MINI_OK);
            check("transfer_poll unsupported", hal_spi_transfer_poll(&g_dev, 5u) == MINI_ERR_NOTSUPP);
        }

        void reconfig()
        {
            g_dev.cfg.data_width     = 1u;
            g_dev.cfg.bit_order      = 1u;
            g_dev.cfg.clock_speed_hz = 4000000u;

            check("re-open applies 16-bit LSB", hal_spi_dev_hw_open(&g_dev) == MINI_OK);
            check_eq("CFG1 16-bit width", *mmio_reg(kSpi4, kCfg1) & 0x1Fu, 15u);
            check("CFG2 LSB first set", (*mmio_reg(kSpi4, kCfg2) & kCfg2Lsb) != 0u);
            check("CFG2 master retained", (*mmio_reg(kSpi4, kCfg2) & kCfg2Master) != 0u);

            g_dev.cfg.data_width = 0u;
            g_dev.cfg.bit_order  = 0u;
            check("restore 8-bit MSB",
                  (hal_spi_dev_hw_open(&g_dev) == MINI_OK) &&
                      ((*mmio_reg(kSpi4, kCfg2) & kCfg2Lsb) == 0u));
        }

        void unsupported()
        {
            std::uint8_t buf[4] = {};
            std::uint8_t out[4] = {};
            std::size_t  got    = 0u;

            check("async transfer unsupported",
                  hal_spi_transfer_async(&g_dev, buf, out, 4u, nullptr, nullptr) == MINI_ERR_NOTSUPP);
            check("async result unsupported",
                  hal_spi_get_trans_result(&g_dev, out, sizeof(out), &got, 5u) == MINI_ERR_NOTSUPP);
            check("slave sync unsupported",
                  hal_spi_slave_sync(&g_dev, buf, out, 4u, 5u) == MINI_ERR_NOTSUPP);
            check("slave queue TX unsupported",
                  hal_spi_slave_queue_tx(&g_dev, buf, 4u, 5u) == MINI_ERR_NOTSUPP);
        }

        void close()
        {
            check("dev_hw_close OK", hal_spi_dev_hw_close(&g_dev) == MINI_OK);
            check("SPE cleared", (*mmio_reg(kSpi4, kCr1) & kCr1Spe) == 0u);
            check("CS high after close", (*mmio_reg(kGpioB, 0x14u) & kCsPin) != 0u);
            check("bus_host_deinit OK", hal_spi_bus_host_deinit(&g_host) == MINI_OK);
            check("bus_ready cleared", !g_host.bus_ready);
        }

        void guards()
        {
            check("null hw_open rejected", hal_spi_dev_hw_open(nullptr) == MINI_ERR_INVAL);
            check("null hw_close rejected", hal_spi_dev_hw_close(nullptr) == MINI_ERR_INVAL);
            check("null bus deinit rejected", hal_spi_bus_host_deinit(nullptr) == MINI_ERR_INVAL);
        }
    };

    TestCase& hal_spi_case() noexcept
    {
        static HalSpiCase s_case;
        return s_case;
    }
} // namespace test
