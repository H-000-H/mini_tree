/**
 * @file hal-i2c-case.cc
 * @brief Phase 07: I2C HAL 读写回显、先写后读及无应答超时验证
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "hal-i2c-case.hh"
#include "hal_i2c.h"
#include "hw-spin.hh"

#include <cstdio>
#include <cstring>

namespace
{
    constexpr std::uintptr_t kI2c1 = 0x40005400u;
    constexpr std::uint32_t  kAddr = 0x50u;

    hal_i2c_bus_host g_host{};
    hal_i2c_dev      g_dev{};

    hal_i2c_pin_cfg make_pin(std::uintptr_t port, std::uint32_t pin) noexcept
    {
        hal_i2c_pin_cfg p{};
        p.port        = port;
        p.pin         = static_cast<std::uint16_t>(pin);
        p.clk_bus     = 0x58024500u;
        p.af          = 4u;
        p.output_type = 1u;
        p.speed       = 3u;
        p.mode        = 2u;
        p.pull        = 1u;
        return p;
    }
} // namespace

namespace test
{
    class HalI2cCase final : public TestCase
    {
    public:
        std::uint8_t id() const noexcept override { return 7u; }
        const char*  tag() const noexcept override { return "i2c"; }
        const char*  title() const noexcept override { return "I2C HAL"; }
        CaseGroup    group() const noexcept override { return CaseGroup::Hal; }

        void run() override
        {
            bind();
            open();
            echo_exchange();
            errors();
            close();
        }

    private:
        void bind()
        {
            hal_i2c_bus_config cfg{};
            cfg.i2c      = kI2c1;
            cfg.bus_role = HAL_I2C_BUS_ROLE_MASTER;
            cfg.irqn     = -1;
            cfg.scl      = make_pin(0x58020400u, (1u << 8));
            cfg.sda      = make_pin(0x58020400u, (1u << 9));

            check("bus_host_init OK", hal_i2c_bus_host_init(&g_host, 0, &cfg) == MINI_OK);
            check("I2C base cached", g_host.i2c == kI2c1);
            check("null host rejected", hal_i2c_bus_host_init(nullptr, 0, &cfg) == MINI_ERR_INVAL);
            check("null cfg rejected", hal_i2c_bus_host_init(&g_host, 0, nullptr) == MINI_ERR_INVAL);
            check("re-init restores host", hal_i2c_bus_host_init(&g_host, 0, &cfg) == MINI_OK);
        }

        void open()
        {
            hal_i2c_device_config dcfg{};
            dcfg.clock_speed_hz = 100000u;
            dcfg.ack_enable     = 1u;
            dcfg.address        = kAddr;
            dcfg.addr_width     = 0u;

            check("dev_init OK", hal_i2c_dev_init(&g_dev, &g_host, &dcfg) == MINI_OK);
            check("ctlr bound", g_dev.ctlr == &g_host);
            check("dev_hw_open OK", hal_i2c_dev_hw_open(&g_dev) == MINI_OK);
            check("CR1 PE enabled", (*mmio_reg(kI2c1, 0x00u) & 1u) != 0u);
        }

        void echo_exchange()
        {
            const std::uint8_t tx[4] = { 0x11u, 0x22u, 0x33u, 0x44u };
            std::uint8_t       rx[4] = {};

            check("write 4 bytes OK", hal_i2c_write(&g_dev, tx, sizeof(tx), 20u) == MINI_OK);
            check("read 4 bytes OK", hal_i2c_read(&g_dev, rx, sizeof(rx), 20u) == MINI_OK);
            check("echo payload match", std::memcmp(tx, rx, sizeof(tx)) == 0);

            std::uint8_t rx2[4] = {};
            check("sync write-then-read OK", hal_i2c_sync(&g_dev, tx, rx2, sizeof(tx), 20u) == MINI_OK);
            check("sync payload match", std::memcmp(tx, rx2, sizeof(tx)) == 0);
        }

        void errors()
        {
            hal_i2c_dev  bad{};
            std::uint8_t buf[2] = {};

            bad.ctlr        = &g_host;
            bad.cfg         = g_dev.cfg;
            bad.cfg.address = 0x7Eu;
            bad.hw_open     = 1;

            const mt_err_t err = hal_i2c_write(&bad, buf, 1u, 5u);
            check("absent slave fails cleanly", (err == MINI_ERR_IO) || (err == MINI_ERR_TIMEOUT));

            check("null dev rejected", hal_i2c_write(nullptr, buf, 1u, 10u) == MINI_ERR_INVAL);
            check("null buf rejected", hal_i2c_write(&g_dev, nullptr, 1u, 10u) == MINI_ERR_INVAL);
            check("zero length rejected", hal_i2c_write(&g_dev, buf, 0u, 10u) == MINI_ERR_INVAL);
            check("DMA write unsupported", hal_i2c_dma_write(&g_dev, buf, 1u, 10u) == MINI_ERR_NOTSUPP);
            check("DMA read unsupported", hal_i2c_dma_read(&g_dev, buf, 1u, 10u) == MINI_ERR_NOTSUPP);
            check("DMA write-then-read unsupported",
                  hal_i2c_dma_write_then_read(&g_dev, buf, buf, 1u, 10u) == MINI_ERR_NOTSUPP);
        }

        void close()
        {
            check("dev_hw_close OK", hal_i2c_dev_hw_close(&g_dev) == MINI_OK);
            check("bus_host_deinit OK", hal_i2c_bus_host_deinit(&g_host) == MINI_OK);
            check("CR1 PE cleared", (*mmio_reg(kI2c1, 0x00u) & 1u) == 0u);
        }
    };

    TestCase& hal_i2c_case() noexcept
    {
        static HalI2cCase s_case;
        return s_case;
    }
} // namespace test
