/**
 * @file vfs-dts-case.cc
 * @brief Phase 04: 校验 dtc-lite 生成的节点属性、依赖拓扑及硬件直投效果
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "vfs-dts-case.hh"
#include "board_devtable.h"
#include "hal_gpio.h"
#include "hal_uart.h"
#include "hw-spin.hh"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace
{
    constexpr std::uintptr_t kUsart1    = 0x40011000u;
    constexpr std::uint32_t  kBrr115200 = 0x6C8u;

    const char* prop_str(device_id_t id, const char* key) noexcept
    {
        const device_node* node = board_node_get(id);
        if (!node || !node->props)
            return nullptr;

        for (std::uint32_t i = 0u; i < node->prop_count; ++i)
        {
            if (std::strcmp(node->props[i].key, key) == 0)
                return node->props[i].value;
        }
        return nullptr;
    }

    bool prop_u32(device_id_t id, const char* key, std::uint32_t expected) noexcept
    {
        const char* val = prop_str(id, key);
        if (!val)
            return false;
        return static_cast<std::uint32_t>(std::strtoul(val, nullptr, 0)) == expected;
    }

    hal_uart_bus_host g_uart_host{};
    hal_uart_dev      g_uart_dev{};
    hal_gpio_dev_t    g_led{};
} // namespace

namespace test
{
    class VfsDtsCase final : public TestCase
    {
    public:
        std::uint8_t id() const noexcept override { return 4u; }
        const char*  tag() const noexcept override { return "dts"; }
        const char*  title() const noexcept override { return "Board DTS Table & Direct-Inject"; }
        CaseGroup    group() const noexcept override { return CaseGroup::Vfs; }

        void run() override
        {
            node_shape();
            node_values();
            relations();
            drives_uart();
            drives_gpio();
        }

    private:
        void node_shape()
        {
            check_eq("device count matches DTS", static_cast<std::uint32_t>(board_dev_count()), 16u);
            check_eq("find uart by compat",
                     static_cast<std::uint32_t>(board_dev_find_by_compat("mt-uart")),
                     static_cast<std::uint32_t>(DEV_ID_UART_1));
            check_eq("find spi by label",
                     static_cast<std::uint32_t>(board_dev_find_by_label("spi4")),
                     static_cast<std::uint32_t>(DEV_ID_SPI_4));
            check_eq("find gpio by label",
                     static_cast<std::uint32_t>(board_dev_find_by_label("gpio-led0")),
                     static_cast<std::uint32_t>(DEV_ID_GPIOS_PIN_0));
            check_eq("missing label returns sentinel",
                     static_cast<std::uint32_t>(board_dev_find_by_label("no-such-node")), 0xFFu);

            const device_node* uart = board_node_get(DEV_ID_UART_1);
            check("node carries full path", uart && uart->path && (std::strstr(uart->path, "uart@1") != nullptr));
            check("node status is okay", uart && (uart->status != 0u));
        }

        void node_values()
        {
            check("uart-base", prop_u32(DEV_ID_UART_1, "uart-base", 0x40011000u));
            check("uart-baud", prop_u32(DEV_ID_UART_1, "uart-baud", 115200u));
            check("tx-pin", prop_u32(DEV_ID_UART_1, "tx-pin", 0x200u));
            check("rx-pin", prop_u32(DEV_ID_UART_1, "rx-pin", 0x400u));
            check("tx-af", prop_u32(DEV_ID_UART_1, "tx-af", 7u));

            check("gpio-port", prop_u32(DEV_ID_GPIOS_PIN_0, "gpio-port", 0x58020400u));
            check("gpio-pin", prop_u32(DEV_ID_GPIOS_PIN_0, "gpio-pin", 0x1u));
            check("gpio-mode", prop_u32(DEV_ID_GPIOS_PIN_0, "gpio-mode", 1u));
            check("gpio-clk", prop_u32(DEV_ID_GPIOS_PIN_0, "gpio-clk", 0x58024500u));

            check("spi-base", prop_u32(DEV_ID_SPI_4, "spi-base", 0x40013400u));
            check("sclk-pin", prop_u32(DEV_ID_SPI_4, "sclk-pin", 0x2000u));
            check("miso-pin", prop_u32(DEV_ID_SPI_4, "miso-pin", 0x4000u));
            check("mosi-pin", prop_u32(DEV_ID_SPI_4, "mosi-pin", 0x8000u));
            check("missing prop returns nullptr", prop_str(DEV_ID_UART_1, "no-such-prop") == nullptr);
        }

        void relations()
        {
            int                count = 0;
            const device_id_t* kids  = board_cascade_get(DEV_ID_SPI_4, &count);

            check("SPI host cascades 1 client", (kids != nullptr) && (count == 1));
            check("SPI client ID matches", (kids != nullptr) && (kids[0] == DEV_ID_SPI_CLIENT_0));

            const device_id_t* order = board_probe_order();
            check("probe order non-null", order != nullptr);
            check_eq("probe order count=16", static_cast<std::uint32_t>(board_probe_order_count()), 16u);
        }

        void drives_uart()
        {
            hal_uart_config cfg{};
            cfg.uart      = static_cast<std::uintptr_t>(std::strtoul(prop_str(DEV_ID_UART_1, "uart-base"), nullptr, 0));
            cfg.baud_rate = static_cast<std::uint32_t>(std::strtoul(prop_str(DEV_ID_UART_1, "uart-baud"), nullptr, 0));
            cfg.irqn      = -1;
            cfg.it_enable = 0u;
            cfg.stop_bits = 1u;

            cfg.tx.port  = static_cast<std::uintptr_t>(std::strtoul(prop_str(DEV_ID_UART_1, "tx-port"), nullptr, 0));
            cfg.tx.pin   = static_cast<std::uint16_t>(std::strtoul(prop_str(DEV_ID_UART_1, "tx-pin"), nullptr, 0));
            cfg.tx.af    = static_cast<std::uint32_t>(std::strtoul(prop_str(DEV_ID_UART_1, "tx-af"), nullptr, 0));
            cfg.tx.mode  = 2u;
            cfg.tx.speed = 3u;

            cfg.rx.port  = static_cast<std::uintptr_t>(std::strtoul(prop_str(DEV_ID_UART_1, "rx-port"), nullptr, 0));
            cfg.rx.pin   = static_cast<std::uint16_t>(std::strtoul(prop_str(DEV_ID_UART_1, "rx-pin"), nullptr, 0));
            cfg.rx.af    = static_cast<std::uint32_t>(std::strtoul(prop_str(DEV_ID_UART_1, "rx-af"), nullptr, 0));
            cfg.rx.mode  = 2u;
            cfg.rx.speed = 3u;

            check_eq("DTS UART base matches", static_cast<std::uint32_t>(cfg.uart), kUsart1);
            check("UART init from DTS", hal_uart_dev_init(&g_uart_host, &cfg) == MINI_OK);
            g_uart_dev.ctlr = &g_uart_host;
            check("UART open from DTS", hal_uart_dev_hw_open(&g_uart_host) == MINI_OK);
            check_eq("BRR matches DTS baud", *mmio_reg(kUsart1, 0x0Cu), kBrr115200);

            const char* line = "  dts: line driven by DTS properties\n";
            check("UART TX via DTS config",
                  hal_uart_write(&g_uart_dev, reinterpret_cast<const std::uint8_t*>(line),
                                 std::strlen(line), 10u) == MINI_OK);
        }

        void drives_gpio()
        {
            g_led.port      = static_cast<std::uintptr_t>(std::strtoul(prop_str(DEV_ID_GPIOS_PIN_0, "gpio-port"), nullptr, 0));
            g_led.pin       = static_cast<std::uint32_t>(std::strtoul(prop_str(DEV_ID_GPIOS_PIN_0, "gpio-pin"), nullptr, 0));
            g_led.clk_bus   = static_cast<std::uintptr_t>(std::strtoul(prop_str(DEV_ID_GPIOS_PIN_0, "gpio-clk"), nullptr, 0));
            g_led.cfg.mode  = static_cast<std::uint32_t>(std::strtoul(prop_str(DEV_ID_GPIOS_PIN_0, "gpio-mode"), nullptr, 0));
            g_led.cfg.pull  = 0u;
            g_led.cfg.speed = 3u;
            g_led.is_used   = true;

            check("GPIO init from DTS", hal_gpio_init(&g_led) == MINI_OK);
            check("GPIO set high", hal_gpio_fast_set_level(&g_led, 1) == MINI_OK);
            check("ODR bit set", (*mmio_reg(0x58020400u, 0x14u) & 1u) != 0u);
            check("GPIO set low", hal_gpio_fast_set_level(&g_led, 0) == MINI_OK);

            MINI_IGNORE_RESULT(hal_uart_dev_hw_close(&g_uart_host));
            check("re-open console UART", hal_uart_dev_hw_open(&g_uart_host) == MINI_OK);
        }
    };

    TestCase& vfs_dts_case() noexcept
    {
        static VfsDtsCase s_case;
        return s_case;
    }
} // namespace test
