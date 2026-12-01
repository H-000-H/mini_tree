/**
 * @file hal-uart-case.cc
 * @brief Phase 02: UART HAL 寄存器配置、超时路径及双节点 Hub 互收验证
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "hal-uart-case.hh"
#include "hal_uart.h"
#include "hw-spin.hh"

#include <cstdio>
#include <cstring>

namespace
{
    constexpr std::uintptr_t kUsart1      = 0x40011000u;
    constexpr std::uintptr_t kUsart6      = 0x40011400u;
    constexpr std::uintptr_t kUsart2      = 0x40004400u;
    constexpr std::uintptr_t kUsart3      = 0x40004800u;
    constexpr std::uintptr_t kGpioA       = 0x58020000u;
    constexpr std::uintptr_t kGpioB       = 0x58020400u;
    constexpr std::uintptr_t kRccAhb4enr  = 0x58024500u;

    constexpr std::uint32_t kCr1          = 0x00u;
    constexpr std::uint32_t kBrr          = 0x0Cu;
    constexpr std::uint32_t kCr1Ue        = 1u << 0;
    constexpr std::uint32_t kCr1Re        = 1u << 2;
    constexpr std::uint32_t kCr1Te        = 1u << 3;
    constexpr std::uint32_t kBrr115200    = 0x6C8u;
    constexpr std::uint32_t kPinTx9       = 1u << 9;
    constexpr std::uint32_t kPinRx10      = 1u << 10;

    hal_uart_bus_host g_host{};
    hal_uart_dev      g_dev{};
    hal_uart_bus_host g_host2{};
    hal_uart_bus_host g_host3{};

    hal_uart_pin_cfg make_pin(std::uintptr_t port, std::uint32_t pin, std::uint32_t pull) noexcept
    {
        hal_uart_pin_cfg p{};
        p.port        = port;
        p.pin         = static_cast<std::uint16_t>(pin);
        p.clk_bus     = kRccAhb4enr;
        p.af          = 7u;
        p.output_type = 0u;
        p.speed       = 3u;
        p.mode        = 2u;
        p.pull        = pull;
        return p;
    }
} // namespace

namespace test
{
    class HalUartCase final : public TestCase
    {
    public:
        std::uint8_t id() const noexcept override { return 2u; }
        const char*  tag() const noexcept override { return "uart"; }
        const char*  title() const noexcept override { return "UART HAL"; }
        CaseGroup    group() const noexcept override { return CaseGroup::Hal; }

        void run() override
        {
            dev_init();
            hw_open();
            transmit();
            receive();
            dma_and_virq();
            two_nodes();
            hw_close();
            guards();
        }

    private:
        void dev_init()
        {
            hal_uart_config cfg{};
            cfg.uart      = kUsart1;
            cfg.baud_rate = 115200u;
            cfg.irqn      = -1;
            cfg.it_enable = 0u;
            cfg.stop_bits = 1u;
            cfg.direction = 0u;
            cfg.tx        = make_pin(kGpioA, kPinTx9, 0u);
            cfg.rx        = make_pin(kGpioA, kPinRx10, 1u);

            check("dev_init returns OK", hal_uart_dev_init(&g_host, &cfg) == MINI_OK);
            check("base address cached", g_host.uart == kUsart1);
            check("initial hw_inited is false", !g_host.hw_inited);
            check("null host rejected", hal_uart_dev_init(nullptr, &cfg) == MINI_ERR_INVAL);
            check("null cfg rejected", hal_uart_dev_init(&g_host, nullptr) == MINI_ERR_INVAL);

            cfg.baud_rate = 0u;
            check("zero baud_rate rejected", hal_uart_dev_init(&g_host, &cfg) == MINI_ERR_INVAL);

            cfg.baud_rate = 115200u;
            check("re-init restores valid config", hal_uart_dev_init(&g_host, &cfg) == MINI_OK);

            g_dev.ctlr    = &g_host;
            g_dev.hw_open = 0;
        }

        void hw_open()
        {
            check("hw_open returns OK", hal_uart_dev_hw_open(&g_host) == MINI_OK);
            check("hw_inited set", g_host.hw_inited);

            const std::uint32_t cr1    = *mmio_reg(kUsart1, kCr1);
            const std::uint32_t mode18 = (*mmio_reg(kGpioA, 0x00u) >> 18) & 3u;
            const std::uint32_t afr0   = *mmio_reg(kGpioA, 0x20u);
            const std::uint32_t afr1   = *mmio_reg(kGpioA, 0x24u);

            check("CR1 UE enabled", (cr1 & kCr1Ue) != 0u);
            check("CR1 TE enabled", (cr1 & kCr1Te) != 0u);
            check("CR1 RE enabled", (cr1 & kCr1Re) != 0u);
            check_eq("BRR matches 115200", *mmio_reg(kUsart1, kBrr), kBrr115200);
            check_eq("TX pin in AF mode", mode18, 2u);
            check_eq("PA9 AF=7", (afr0 >> 4) & 0xFu, 7u);
            check_eq("PA10 AF=7", (afr1 >> 8) & 0xFu, 7u);
        }

        void transmit()
        {
            const char* line = "  uart: direct hal_uart_write via USART1\n";

            check("null dev write rejected",
                  hal_uart_write(nullptr, reinterpret_cast<const std::uint8_t*>(line), 1u, 1u) == MINI_ERR_INVAL);
            check("zero-length write succeeds",
                  hal_uart_write(&g_dev, reinterpret_cast<const std::uint8_t*>(line), 0u, 1u) == MINI_OK);
            check("null buffer with non-zero length rejected",
                  hal_uart_write(&g_dev, nullptr, 4u, 1u) == MINI_ERR_INVAL);
            check("transmit marker line",
                  hal_uart_write(&g_dev, reinterpret_cast<const std::uint8_t*>(line),
                                 std::strlen(line), 10u) == MINI_OK);
        }

        void receive()
        {
            std::uint8_t byte = 0u;
            check("idle RX times out", hal_uart_read(&g_dev, &byte, 1u, 1u) == MINI_ERR_TIMEOUT);
            check("null RX buffer rejected", hal_uart_read(&g_dev, nullptr, 1u, 1u) == MINI_ERR_INVAL);
            check("zero-length RX succeeds", hal_uart_read(&g_dev, &byte, 0u, 1u) == MINI_OK);
        }

        void dma_and_virq()
        {
            std::uint8_t byte = 0x5Au;
            check("DMA write unsupported", hal_uart_write_dma(&g_dev, &byte, 1u, 1u) == MINI_ERR_NOTSUPP);
            check("DMA abort unsupported", hal_uart_dma_abort(&g_dev) == MINI_ERR_NOTSUPP);

            check_eq("USART1 VIRQ index", static_cast<std::uint32_t>(hal_uart_virq_index(kUsart1)), 0u);
            check_eq("USART2 VIRQ index", static_cast<std::uint32_t>(hal_uart_virq_index(kUsart2)), 1u);
            check_eq("USART6 VIRQ index", static_cast<std::uint32_t>(hal_uart_virq_index(kUsart6)), 5u);
            check_eq("unknown base VIRQ index", static_cast<std::uint32_t>(hal_uart_virq_index(0x12345000u)), 0xFFFFFFFFu);
        }

        void two_nodes()
        {
            hal_uart_config cfg2 = g_host.cfg;
            hal_uart_config cfg3 = g_host.cfg;
            hal_uart_dev    dev2{};
            hal_uart_dev    dev3{};

            cfg2.uart = kUsart2;
            cfg2.tx   = make_pin(kGpioA, (1u << 2), 0u);
            cfg2.rx   = make_pin(kGpioA, (1u << 3), 1u);

            cfg3.uart = kUsart3;
            cfg3.tx   = make_pin(kGpioB, (1u << 10), 0u);
            cfg3.rx   = make_pin(kGpioB, (1u << 11), 1u);

            check("USART2 init", hal_uart_dev_init(&g_host2, &cfg2) == MINI_OK);
            check("USART3 init", hal_uart_dev_init(&g_host3, &cfg3) == MINI_OK);
            check("USART2 open", hal_uart_dev_hw_open(&g_host2) == MINI_OK);
            check("USART3 open", hal_uart_dev_hw_open(&g_host3) == MINI_OK);

            dev2.ctlr    = &g_host2;
            dev2.hw_open = 1;
            dev3.ctlr    = &g_host3;
            dev3.hw_open = 1;

            {
                const char*  msg = "uart2 -> uart3";
                std::uint8_t rx[16]{};

                check("USART2 TX",
                      hal_uart_write(&dev2, reinterpret_cast<const std::uint8_t*>(msg),
                                     std::strlen(msg), 20u) == MINI_OK);
                check("USART3 RX", hal_uart_read(&dev3, rx, std::strlen(msg), 50u) == MINI_OK);
                check("USART2->USART3 payload match", std::memcmp(rx, msg, std::strlen(msg)) == 0);
            }

            {
                const char*  msg = "uart3 -> uart2";
                std::uint8_t rx[16]{};

                check("USART3 TX",
                      hal_uart_write(&dev3, reinterpret_cast<const std::uint8_t*>(msg),
                                     std::strlen(msg), 20u) == MINI_OK);
                check("USART2 RX", hal_uart_read(&dev2, rx, std::strlen(msg), 50u) == MINI_OK);
                check("USART3->USART2 payload match", std::memcmp(rx, msg, std::strlen(msg)) == 0);
            }
        }

        void hw_close()
        {
            check("hw_close returns OK", hal_uart_dev_hw_close(&g_host) == MINI_OK);
            check("CR1 cleared on close", *mmio_reg(kUsart1, kCr1) == 0u);
            check("hw_inited cleared", !g_host.hw_inited);
            check("re-open console UART", hal_uart_dev_hw_open(&g_host) == MINI_OK);
        }

        void guards()
        {
            check("null hw_open rejected", hal_uart_dev_hw_open(nullptr) == MINI_ERR_INVAL);
            check("null hw_close rejected", hal_uart_dev_hw_close(nullptr) == MINI_ERR_INVAL);
        }
    };

    TestCase& hal_uart_case() noexcept
    {
        static HalUartCase s_case;
        return s_case;
    }
} // namespace test
