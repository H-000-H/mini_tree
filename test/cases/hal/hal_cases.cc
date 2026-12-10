/**
 * @file hal_cases.cc
 * @brief HAL 层测试用例合集：平台冒烟与 GPIO/UART/SPI/ADC/FDCAN/I2C 寄存器级验证
 * @note  每个用例进入时快照关键寄存器现场、退出时恢复，避免干扰后续 VFS 用例
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "hal_cases.hh"
#include "hal_gpio.h"
#include "hal_uart.h"
#include "hal_spi.h"
#include "hal_adc.h"
#include "hal_can.h"
#include "hal_i2c.h"
#include "hw-spin.hh"

#include <cstdio>
#include <cstring>

namespace test
{
    // Phase 00: 平台 MMIO 冒烟
    namespace hal_smoke_detail
    {
        constexpr std::uintptr_t kGpioABase  = 0x58020000u;
        constexpr std::uintptr_t kGpioBBase  = 0x58020400u;
        constexpr std::uintptr_t kAdc3Base   = 0x58026000u;
        constexpr std::uintptr_t kFdcan1Base = 0x4000A000u;

        constexpr std::uint32_t kGpioModer = 0x00u;
        constexpr std::uint32_t kGpioIdr   = 0x10u;
        constexpr std::uint32_t kGpioOdr   = 0x14u;
        constexpr std::uint32_t kGpioBsrr  = 0x18u;

        constexpr std::uint32_t kAdcIsr  = 0x00u;
        constexpr std::uint32_t kAdcCr   = 0x08u;
        constexpr std::uint32_t kAdcSqr1 = 0x30u;
        constexpr std::uint32_t kAdcDr   = 0x40u;

        constexpr std::uint32_t kFdcanCrel    = 0x18u;
        constexpr std::uint32_t kAdcCrAden    = 1u << 28;
        constexpr std::uint32_t kAdcCrAdstart = 1u << 2;
        constexpr std::uint32_t kAdcDoneMask  = 0x1004u;

        class HalSmokeCase final : public TestCase
        {
        public:
            std::uint8_t id() const noexcept override { return 0u; }
            const char*  tag() const noexcept override { return "smoke"; }
            const char*  title() const noexcept override { return "Platform MMIO Smoke"; }
            CaseGroup    group() const noexcept override { return CaseGroup::Hal; }

            void run() override
            {
                gpio_bits();
                adc_conversion();
                can_presence();
            }

        private:
            void gpio_bits()
            {
                *mmio_reg(kGpioABase, kGpioModer) &= ~(3u << 10);
                *mmio_reg(kGpioABase, kGpioModer) |= (1u << 10);

                *mmio_reg(kGpioABase, kGpioBsrr) = (1u << 5);
                check("gpio: BSRR set updates ODR", (*mmio_reg(kGpioABase, kGpioOdr) & (1u << 5)) != 0u);
                check("gpio: IDR tracks driven level", (*mmio_reg(kGpioABase, kGpioIdr) & (1u << 5)) != 0u);

                *mmio_reg(kGpioABase, kGpioBsrr) = (1u << (5 + 16));
                check("gpio: BSRR reset clears ODR", (*mmio_reg(kGpioABase, kGpioOdr) & (1u << 5)) == 0u);

                *mmio_reg(kGpioBBase, kGpioModer) &= ~3u;
                *mmio_reg(kGpioBBase, kGpioModer) |= 1u;
                *mmio_reg(kGpioBBase, kGpioBsrr) = 1u;
                check("gpio: Port B independent from Port A",
                      ((*mmio_reg(kGpioBBase, kGpioOdr) & 1u) != 0u) &&
                          ((*mmio_reg(kGpioABase, kGpioOdr) & 1u) == 0u));
                *mmio_reg(kGpioBBase, kGpioBsrr) = (1u << 16);

                check_eq("gpio: MODER readback", ((*mmio_reg(kGpioABase, kGpioModer) >> 10) & 3u), 1u);
            }

            void adc_conversion()
            {
                AdcRegGuard guard(kAdc3Base);

                *mmio_reg(kAdc3Base, kAdcCr) |= kAdcCrAden;
                check("adc: ADEN bit latched", (*mmio_reg(kAdc3Base, kAdcCr) & kAdcCrAden) != 0u);

                *mmio_reg(kAdc3Base, kAdcSqr1) = 0u;
                *mmio_reg(kAdc3Base, kAdcCr) |= kAdcCrAdstart;

                for (std::uint32_t spin = 0u; spin < 100000u; ++spin)
                {
                    if ((*mmio_reg(kAdc3Base, kAdcIsr) & kAdcDoneMask) != 0u)
                        break;
                }

                const std::uint32_t isr = *mmio_reg(kAdc3Base, kAdcIsr);
                const std::uint32_t dr  = *mmio_reg(kAdc3Base, kAdcDr);

                std::printf("  adc: ISR=%08lx DR=%08lx\n",
                            static_cast<unsigned long>(isr), static_cast<unsigned long>(dr));

                check("adc: conversion completed", (isr & kAdcDoneMask) != 0u);
                check("adc: DR within 16-bit range", dr <= 0xFFFFu);
            }

            void can_presence()
            {
                const std::uint32_t crel = *mmio_reg(kFdcan1Base, kFdcanCrel);
                std::printf("  can: CREL=%08lx\n", static_cast<unsigned long>(crel));
                check("can: core release register responds", crel != 0u);
            }
        };
    } // namespace hal_smoke_detail

    // Phase 01: GPIO
    namespace hal_gpio_detail
    {
        constexpr std::uintptr_t kGpioA      = 0x58020000u;
        constexpr std::uintptr_t kGpioB      = 0x58020400u;
        constexpr std::uintptr_t kRccAhb4enr = 0x58024500u;

        constexpr std::uint32_t kModer   = 0x00u;
        constexpr std::uint32_t kOtyper  = 0x04u;
        constexpr std::uint32_t kOspeedr = 0x08u;
        constexpr std::uint32_t kPupdr   = 0x0Cu;
        constexpr std::uint32_t kOdr     = 0x14u;
        constexpr std::uint32_t kAfr0    = 0x20u;
        constexpr std::uint32_t kAfr1    = 0x24u;

        constexpr std::uint32_t kModeOutput = 1u;
        constexpr std::uint32_t kModeAf     = 2u;
        constexpr std::uint32_t kModeAnalog = 3u;
        constexpr std::uint32_t kPullDown   = 2u;

        inline std::uint32_t field2(std::uintptr_t base, std::uint32_t off, std::uint32_t idx) noexcept
        {
            return (*test::mmio_reg(base, off) >> (idx * 2u)) & 3u;
        }

        class HalGpioCase final : public TestCase
        {
        public:
            std::uint8_t id() const noexcept override { return 1u; }
            const char*  tag() const noexcept override { return "gpio"; }
            const char*  title() const noexcept override { return "GPIO HAL"; }
            CaseGroup    group() const noexcept override { return CaseGroup::Hal; }

            void run() override
            {
                fixture();
                init_pins();
                level();
                config();
                af_and_mode();
                high_pin();
                deinit();
                guards();
            }

        private:
            void fixture()
            {
                pa5_ = hal_gpio_dev_t{};
                pa5_.port    = kGpioA;
                pa5_.pin     = (1u << 5);
                pa5_.clk_bus = kRccAhb4enr;
                pa5_.cfg.mode = kModeOutput;
                pa5_.is_used  = true;

                pb14_ = hal_gpio_dev_t{};
                pb14_.port    = kGpioB;
                pb14_.pin     = (1u << 14);
                pb14_.clk_bus = kRccAhb4enr;
                pb14_.cfg.mode = kModeOutput;
                pb14_.is_used  = true;
            }

            void init_pins()
            {
                check("init returns MINI_OK", hal_gpio_init(&pa5_) == MINI_OK);
                check("is_used preserved", pa5_.is_used);
                check_eq("MODER written", field2(kGpioA, kModer, 5u), kModeOutput);
                check("port clock enabled", (*mmio_reg(kRccAhb4enr, 0u) & 1u) != 0u);
            }

            void level()
            {
                int val = -1;

                check("set level high", hal_gpio_fast_set_level(&pa5_, 1) == MINI_OK);
                check("ODR bit set", (*mmio_reg(kGpioA, kOdr) & (1u << 5)) != 0u);
                check("get level high", (hal_gpio_fast_get_level(&pa5_, &val) == MINI_OK) && (val == 1));

                check("set level low", hal_gpio_fast_set_level(&pa5_, 0) == MINI_OK);
                check("ODR bit cleared", (*mmio_reg(kGpioA, kOdr) & (1u << 5)) == 0u);
                check("get level low", (hal_gpio_fast_get_level(&pa5_, &val) == MINI_OK) && (val == 0));

                check("toggle high", hal_gpio_fast_toggle(&pa5_) == MINI_OK);
                check("read high after toggle",
                      (hal_gpio_fast_get_level(&pa5_, &val) == MINI_OK) && (val == 1));
                check("toggle back low",
                      (hal_gpio_fast_toggle(&pa5_) == MINI_OK) &&
                          (hal_gpio_fast_get_level(&pa5_, &val) == MINI_OK) && (val == 0));
            }

            void config()
            {
                std::uint32_t mode  = 0xFFu;
                std::uint32_t pull  = 0xFFu;
                std::uint32_t speed = 0xFFu;
                std::uint32_t otype = 0xFFu;
                std::uint32_t af    = 0xFFu;

                check_eq("get_mode", hal_gpio_get_mode(&pa5_, &mode) == MINI_OK ? mode : 0xFFu, kModeOutput);

                check("set_pull pull-down", hal_gpio_set_pull(&pa5_, kPullDown) == MINI_OK);
                check("get_pull pull-down", (hal_gpio_get_pull(&pa5_, &pull) == MINI_OK) && (pull == kPullDown));
                check_eq("PUPDR written", field2(kGpioA, kPupdr, 5u), kPullDown);

                check("set_speed very-high", hal_gpio_set_speed(&pa5_, 3u) == MINI_OK);
                check("get_speed very-high", (hal_gpio_get_speed(&pa5_, &speed) == MINI_OK) && (speed == 3u));
                check_eq("OSPEEDR written", field2(kGpioA, kOspeedr, 5u), 3u);

                check("set_output_type open-drain", hal_gpio_set_output_type(&pa5_, 1u) == MINI_OK);
                check_eq("cfg records open-drain", pa5_.cfg.output_type, 1u);
                check("get_output_type returns OK", hal_gpio_get_output_type(&pa5_, &otype) == MINI_OK);
                std::printf("  otyper: raw=%08lx readback=%lu\n",
                            static_cast<unsigned long>(*mmio_reg(kGpioA, kOtyper)),
                            static_cast<unsigned long>(otype));
                check("restore push-pull",
                      (hal_gpio_set_output_type(&pa5_, 0u) == MINI_OK) && (pa5_.cfg.output_type == 0u));

                check("set_af AF7", hal_gpio_set_af(&pa5_, 7u) == MINI_OK);
                check("get_af AF7", (hal_gpio_get_af(&pa5_, &af) == MINI_OK) && (af == 7u));
                check_eq("AFR0 nibble=7", (*mmio_reg(kGpioA, kAfr0) >> 20) & 0xFu, 7u);
            }

            void af_and_mode()
            {
                std::uint32_t mode = 0xFFu;
                std::uint32_t af   = 0xFFu;

                check("set_af_mode AF9", hal_gpio_set_af_mode(&pa5_, 9u) == MINI_OK);
                check("mode switched to AF", (hal_gpio_get_mode(&pa5_, &mode) == MINI_OK) && (mode == kModeAf));
                check("AF updated to 9", (hal_gpio_get_af(&pa5_, &af) == MINI_OK) && (af == 9u));
            }

            void high_pin()
            {
                std::uint32_t af  = 0xFFu;
                int           val = -1;

                check("PB14 init", hal_gpio_init(&pb14_) == MINI_OK);
                check("PB14 set_af AF3", hal_gpio_set_af(&pb14_, 3u) == MINI_OK);
                check("PB14 get_af AF3", (hal_gpio_get_af(&pb14_, &af) == MINI_OK) && (af == 3u));
                check_eq("PB14 uses AFR1", (*mmio_reg(kGpioB, kAfr1) >> 24) & 0xFu, 3u);
                check("PB14 isolated from PA5",
                      (hal_gpio_fast_set_level(&pb14_, 1) == MINI_OK) &&
                          (hal_gpio_fast_get_level(&pb14_, &val) == MINI_OK) && (val == 1) &&
                          ((*mmio_reg(kGpioA, kOdr) & (1u << 5)) == 0u));
                MINI_IGNORE_RESULT(hal_gpio_fast_set_level(&pb14_, 0));
            }

            void deinit()
            {
                std::uint32_t mode = 0xFFu;

                check("deinit returns OK", hal_gpio_deinit(&pa5_) == MINI_OK);
                check("deinit clears is_used", !pa5_.is_used);
                check_eq("deinit resets to analog",
                         hal_gpio_get_mode(&pa5_, &mode) == MINI_OK ? mode : 0xFFu, kModeAnalog);
                check("double deinit rejected", hal_gpio_deinit(&pa5_) == MINI_ERR_INVAL);
            }

            void guards()
            {
                int            val  = 0;
                hal_gpio_dev_t idle = pb14_;
                idle.is_used        = false;

                check("null set_level", hal_gpio_fast_set_level(nullptr, 1) == MINI_ERR_INVAL);
                check("null get_level dev", hal_gpio_fast_get_level(nullptr, &val) == MINI_ERR_INVAL);
                check("null get_level out", hal_gpio_fast_get_level(&pb14_, nullptr) == MINI_ERR_INVAL);
                check("null toggle", hal_gpio_fast_toggle(nullptr) == MINI_ERR_INVAL);
                check("null init", hal_gpio_init(nullptr) == MINI_ERR_INVAL);
                check("null deinit", hal_gpio_deinit(nullptr) == MINI_ERR_INVAL);
                check("null set_mode", hal_gpio_set_mode(nullptr, kModeOutput) == MINI_ERR_INVAL);
                check("null get_mode out", hal_gpio_get_mode(&pb14_, nullptr) == MINI_ERR_INVAL);
                check("null set_af", hal_gpio_set_af(nullptr, 1u) == MINI_ERR_INVAL);
                check("null get_af out", hal_gpio_get_af(&pb14_, nullptr) == MINI_ERR_INVAL);
                check("null set_pull", hal_gpio_set_pull(nullptr, 0u) == MINI_ERR_INVAL);
                check("null set_speed", hal_gpio_set_speed(nullptr, 0u) == MINI_ERR_INVAL);
                check("null set_output_type", hal_gpio_set_output_type(nullptr, 0u) == MINI_ERR_INVAL);
                check("null irq_enable", hal_gpio_irq_enable(nullptr) == MINI_ERR_INVAL);

                check("inactive init rejected", hal_gpio_init(&idle) == MINI_ERR_INVAL);
                check("inactive set_mode rejected", hal_gpio_set_mode(&idle, kModeOutput) == MINI_ERR_INVAL);
                check("inactive irq_enable rejected", hal_gpio_irq_enable(&idle) == MINI_ERR_INVAL);

                check("irq_enable sets flag",
                      (hal_gpio_irq_enable(&pb14_) == MINI_OK) && (pb14_.cfg.intr == 1u));
                check("irq_disable clears flag",
                      (hal_gpio_irq_disable(&pb14_) == MINI_OK) && (pb14_.cfg.intr == 0u));
            }

            hal_gpio_dev_t pa5_{};
            hal_gpio_dev_t pb14_{};
        };
    } // namespace hal_gpio_detail

    // Phase 02: UART
    namespace hal_uart_detail
    {
        constexpr std::uintptr_t kUsart1     = 0x40011000u;
        constexpr std::uintptr_t kUsart6     = 0x40011400u;
        constexpr std::uintptr_t kUsart2     = 0x40004400u;
        constexpr std::uintptr_t kUsart3     = 0x40004800u;
        constexpr std::uintptr_t kGpioA      = 0x58020000u;
        constexpr std::uintptr_t kGpioB      = 0x58020400u;
        constexpr std::uintptr_t kRccAhb4enr = 0x58024500u;

        constexpr std::uint32_t kCr1       = 0x00u;
        constexpr std::uint32_t kBrr       = 0x0Cu;
        constexpr std::uint32_t kCr1Ue     = 1u << 0;
        constexpr std::uint32_t kCr1Re     = 1u << 2;
        constexpr std::uint32_t kCr1Te     = 1u << 3;
        constexpr std::uint32_t kBrr115200 = 0x6C8u;
        constexpr std::uint32_t kPinTx9    = 1u << 9;
        constexpr std::uint32_t kPinRx10   = 1u << 10;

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
                dma_unsupported();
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

            void dma_unsupported()
            {
                std::uint8_t byte = 0x5Au;
                check("DMA write unsupported", hal_uart_write_dma(&g_dev, &byte, 1u, 1u) == MINI_ERR_NOTSUPP);
                check("DMA abort unsupported", hal_uart_dma_abort(&g_dev) == MINI_ERR_NOTSUPP);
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
    } // namespace hal_uart_detail

    // Phase 03: SPI
    namespace hal_spi_detail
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

        // SPI4 与 VFS 的 spi4_client 共用，进入时快照、退出时恢复现场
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

        class HalSpiCase final : public TestCase
        {
        public:
            std::uint8_t id() const noexcept override { return 3u; }
            const char*  tag() const noexcept override { return "spi"; }
            const char*  title() const noexcept override { return "SPI HAL"; }
            CaseGroup    group() const noexcept override { return CaseGroup::Hal; }

            void run() override
            {
                // 退出时把 SPI4 现场还给 VFS（spi4_client 还要用它）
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
    } // namespace hal_spi_detail

    // Phase 05: ADC
    namespace hal_adc_detail
    {
        constexpr std::uintptr_t kAdc3       = 0x58026000u;
        constexpr std::uintptr_t kRccAhb4enr = 0x58024500u;

        constexpr std::uint32_t kAdcCr     = 0x08u;
        constexpr std::uint32_t kAdcCfgr   = 0x0Cu;
        constexpr std::uint32_t kAdcSqr1   = 0x30u;
        constexpr std::uint32_t kCrAden    = 1u << 28;
        constexpr std::uint32_t kCrAdstart = 1u << 2;

        hal_adc_device                 g_dev{};
        hal_adc_host_config            g_host{};
        hal_adc_platform_unique_config g_unique{};
        hal_adc_channel_config         g_channels[2]{};

        void build_host() noexcept
        {
            g_channels[0].channel_id  = 3u;
            g_channels[0].rank        = 0u;
            g_channels[0].sample_time = 4u;
            g_channels[1].channel_id  = 4u;
            g_channels[1].rank        = 1u;
            g_channels[1].sample_time = 2u;

            g_host = hal_adc_host_config{};
            g_host.adc_handle             = kAdc3;
            g_host.channels               = g_channels;
            g_host.channel_count          = 2u;
            g_host.config.resolution      = 0u;
            g_host.config.align           = 0u;
            g_host.config.continuous_mode = 0u;
            g_host.config.adc_clk_bus     = static_cast<std::int32_t>(kRccAhb4enr);

            g_unique.private_cfg = kAdc3;
        }

        class HalAdcCase final : public TestCase
        {
        public:
            std::uint8_t id() const noexcept override { return 5u; }
            const char*  tag() const noexcept override { return "adc"; }
            const char*  title() const noexcept override { return "ADC HAL"; }
            CaseGroup    group() const noexcept override { return CaseGroup::Hal; }

            void run() override
            {
                AdcRegGuard guard(kAdc3);

                bind();
                configure();
                convert();
                channels();
                shutdown();
                unsupported();
                guards();
            }

        private:
            void bind()
            {
                build_host();

                check("device_init OK", hal_adc_device_init(&g_dev, &g_unique, &g_host) == MINI_OK);
                check("host pointer bound", g_dev.host == &g_host);
                check("unique pointer bound", g_dev.unique == &g_unique);
                check("handle preserved", g_host.adc_handle == kAdc3);

                hal_adc_device tmp{};
                check("null host rejected", hal_adc_device_init(&tmp, nullptr, nullptr) == MINI_ERR_INVAL);
            }

            void configure()
            {
                check("hal_adc_init OK", hal_adc_init(&g_dev) == MINI_OK);
                check("ADEN set", (*mmio_reg(kAdc3, kAdcCr) & kCrAden) != 0u);
                check_eq("CFGR resolution=16bit", (*mmio_reg(kAdc3, kAdcCfgr) >> 2) & 7u, 0u);
                check_eq("SQR1 length=1 (2 channels)", *mmio_reg(kAdc3, kAdcSqr1) & 0xFu, 1u);
                check_eq("SQR1 first channel=3", (*mmio_reg(kAdc3, kAdcSqr1) >> 6) & 0x1Fu, 3u);

                hal_adc_host_config bad = g_host;
                bad.adc_handle          = 0u;
                g_dev.host              = &bad;
                check("zero handle rejected", hal_adc_init(&g_dev) == MINI_ERR_INVAL);
                g_dev.host = &g_host;
            }

            void convert()
            {
                std::uint16_t value  = 0xFFFFu;
                std::uint32_t status = 0u;

                check("hal_adc_start OK", hal_adc_start(&g_dev) == MINI_OK);
                check("ADSTART set", (*mmio_reg(kAdc3, kAdcCr) & kCrAdstart) != 0u);
                check("poll_for_conversion OK", hal_adc_poll_for_conversion(&g_dev, &status) == MINI_OK);
                check("conversion status non-zero", status != 0u);
                check("hal_adc_stop OK", hal_adc_stop(&g_dev) == MINI_OK);
                check("single channel read_value OK", hal_adc_read_value(&g_dev, 0u, &value) == MINI_OK);
                check("out-of-range channel rejected", hal_adc_read_value(&g_dev, 9u, &value) == MINI_ERR_INVAL);
            }

            void channels()
            {
                std::uint32_t count = 0u;
                std::uint32_t id    = 0u;
                std::uint32_t samp  = 0u;

                check("get_channel_count=2",
                      (hal_adc_get_channel_count(&g_dev, &count) == MINI_OK) && (count == 2u));
                check("channel[0] id=3",
                      (hal_adc_get_channel_id(&g_dev, 0, &id) == MINI_OK) && (id == 3u));
                check("channel[1] sample_time=2",
                      (hal_adc_get_channel_sample_time(&g_dev, 1, &samp) == MINI_OK) && (samp == 2u));
                check("out-of-bounds index rejected", hal_adc_get_channel_id(&g_dev, 5, &id) == MINI_ERR_INVAL);
                check("negative index rejected",
                      hal_adc_get_channel_sample_time(&g_dev, -1, &samp) == MINI_ERR_INVAL);

                check("deinit channel 0 OK", hal_adc_deinit_adcx_channel(&g_dev, 0u) == MINI_OK);
                check("channel count decremented",
                      (hal_adc_get_channel_count(&g_dev, &count) == MINI_OK) && (count == 1u));
                check("remaining channel id=4",
                      (hal_adc_get_channel_id(&g_dev, 0, &id) == MINI_OK) && (id == 4u));
                check_eq("SQR1 length updated to 0", *mmio_reg(kAdc3, kAdcSqr1) & 0xFu, 0u);
            }

            void shutdown()
            {
                check("deinit_all_adcx OK", hal_adc_deinit_all_adcx(&g_dev) == MINI_OK);
                check("ADEN cleared", (*mmio_reg(kAdc3, kAdcCr) & kCrAden) == 0u);

                MINI_IGNORE_RESULT(hal_adc_device_deinit(&g_dev));
                check("host detached", g_dev.host == nullptr);
            }

            void unsupported()
            {
                std::uint16_t val = 0u;
                check("dma_start unsupported", hal_adc_dma_start(&g_dev) == MINI_ERR_NOTSUPP);
                check("dma_it_start unsupported", hal_adc_dma_it_start(&g_dev) == MINI_ERR_NOTSUPP);
                check("dma_it_read_value unsupported", hal_adc_dma_it_read_value(&g_dev, &val) == MINI_ERR_NOTSUPP);
                check("dma_read_value unsupported", hal_adc_dma_read_value(&g_dev, &val) == MINI_ERR_NOTSUPP);
            }

            void guards()
            {
                std::uint16_t val = 0u;
                check("null init rejected", hal_adc_init(nullptr) == MINI_ERR_INVAL);
                check("null start rejected", hal_adc_start(nullptr) == MINI_ERR_INVAL);
                check("null stop rejected", hal_adc_stop(nullptr) == MINI_ERR_INVAL);
                check("null read_value rejected", hal_adc_read_value(nullptr, 0u, &val) == MINI_ERR_INVAL);
                check("null poll status rejected", hal_adc_poll_for_conversion(&g_dev, nullptr) == MINI_ERR_INVAL);
                check("null device_deinit rejected", hal_adc_device_deinit(nullptr) == MINI_ERR_INVAL);
            }
        };
    } // namespace hal_adc_detail

    // Phase 06: FDCAN
    namespace hal_can_detail
    {
        constexpr std::uintptr_t kFdcan1 = 0x4000A000u;
        constexpr std::uintptr_t kFdcan2 = 0x4000A400u;

        constexpr std::uint32_t kCccr     = 0x18u;
        constexpr std::uint32_t kTest     = 0x10u;
        constexpr std::uint32_t kNbtp     = 0x1Cu;
        constexpr std::uint32_t kRxgfc    = 0x80u;
        constexpr std::uint32_t kCccrInit = 1u << 0;
        constexpr std::uint32_t kCccrCce  = 1u << 1;
        constexpr std::uint32_t kTestLbck = 1u << 4;

        hal_can_bus_host g_host{};
        hal_can_bus_host g_host2{};

        // FDCAN1 与 VFS 的 can1_client 共用；恢复前需置 INIT|CCE 才能写配置寄存器，
        // 仅恢复配置类寄存器，状态类寄存器保持不动
        struct FdcanCfgGuard
        {
            static constexpr std::uint32_t kRegs[] = {
                kTest, kCccr, kNbtp, kRxgfc, 0x84u /*SIDFC*/, 0x88u /*XIDFC*/,
                0x90u /*XIDAM*/, 0xA0u /*RXF0C*/, 0xB0u /*RXF1C*/, 0xBCu /*RXESC*/,
                0xC0u /*TXBC*/, 0xC8u /*TXESC*/,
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

        class HalCanCase final : public TestCase
        {
        public:
            std::uint8_t id() const noexcept override { return 6u; }
            const char*  tag() const noexcept override { return "can"; }
            const char*  title() const noexcept override { return "FDCAN HAL"; }
            CaseGroup    group() const noexcept override { return CaseGroup::Hal; }

            void run() override
            {
                // 退出时把 FDCAN1 的回环/分区还给 VFS（can1_client 还要用它）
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
            }

            void open()
            {
                check("hw_open OK", hal_can_hw_open(&g_host) == MINI_OK);
                check("bus_ready set", g_host.bus_ready);
                check_eq("ref_count=1", static_cast<std::uint32_t>(g_host.ref_count), 1u);

                const std::uint32_t cccr = *mmio_reg(kFdcan1, kCccr);
                const std::uint32_t nbtp = *mmio_reg(kFdcan1, kNbtp);

                check("left INIT mode", (cccr & kCccrInit) == 0u);
                check("loopback bit enabled", (*mmio_reg(kFdcan1, kTest) & kTestLbck) != 0u);
                check("NBTP non-zero", nbtp != 0u);
                check_eq("SJW field written", (nbtp >> 25) & 0x7Fu, 3u);

                // 引用计数二次打开/关闭验证：ref_count 2->1 时保持在线，1->0 再重开仍能正常退出 INIT
                check("nested hw_open OK", hal_can_hw_open(&g_host) == MINI_OK);
                check_eq("ref_count=2", static_cast<std::uint32_t>(g_host.ref_count), 2u);
                check("nested hw_close keeps bus_ready", hal_can_hw_close(&g_host) == MINI_OK && g_host.bus_ready);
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
                check_eq("state ERROR_ACTIVE", HAL_CAN_DIAG_STATE(st), HAL_CAN_STATE_ERROR_ACTIVE);
                check_eq("no RX error counters", HAL_CAN_DIAG_REC(st), 0u);
                check_eq("no TX error counters", HAL_CAN_DIAG_TEC(st), 0u);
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

                check("TX standard frame", hal_can_transmit(&g_host, &tx, 20u) == MINI_OK);
                check("RX loopback frame", hal_can_receive(&g_host, &rx, 0u, 20u) == MINI_OK);
                check_eq("standard ID match", rx.can_id, 0x123u);
                check_eq("standard DLC match", static_cast<std::uint32_t>(rx.can_dlc), 4u);
                check("standard payload match",
                      (rx.data[0] == 0xAAu) && (rx.data[1] == 0x55u) &&
                          (rx.data[2] == 0x12u) && (rx.data[3] == 0x34u));

                tx.can_id  = 0x1ABCDEFFu | CAN_EFF_FLAG;
                tx.can_dlc = 8u;
                for (std::uint32_t i = 0u; i < 8u; ++i)
                    tx.data[i] = static_cast<std::uint8_t>(i + 1u);

                check("TX extended frame", hal_can_transmit(&g_host, &tx, 20u) == MINI_OK);
                check("RX extended frame", hal_can_receive(&g_host, &rx, 0u, 20u) == MINI_OK);
                check("extended ID preserved", (rx.can_id & 0x1FFFFFFFu) == 0x1ABCDEFFu);
                check("EFF flag preserved", (rx.can_id & CAN_EFF_FLAG) != 0u);
                check_eq("extended DLC=8", static_cast<std::uint32_t>(rx.can_dlc), 8u);
                check("extended payload intact", (rx.data[0] == 1u) && (rx.data[7] == 8u));

                // 切换路由至 RX FIFO1 并验证收发，再切回 FIFO0
                struct hal_can_filter_config f1{};
                f1.fifo = 1u;
                check("route to FIFO1 OK", hal_can_filter_config(&g_host, &f1) == MINI_OK);
                tx.can_id  = 0x246u;
                tx.can_dlc = 2u;
                tx.data[0] = 0xCAFEu >> 8;
                tx.data[1] = 0xFEu;
                check("TX for FIFO1", hal_can_transmit(&g_host, &tx, 20u) == MINI_OK);
                check("RX from FIFO1", hal_can_receive(&g_host, &rx, 1u, 20u) == MINI_OK);
                check_eq("FIFO1 ID match", rx.can_id, 0x246u);
                f1.fifo = 0u;
                MINI_IGNORE_RESULT(hal_can_filter_config(&g_host, &f1));

                check("empty FIFO timeout", hal_can_receive(&g_host, &rx, 0u, 1u) == MINI_ERR_TIMEOUT);
                check("zero-timeout empty returns AGAIN", hal_can_receive(&g_host, &rx, 0u, 0u) == MINI_ERR_AGAIN);

                can_frame bad = tx;
                bad.can_dlc   = 15u;
                check("invalid DLC rejected", hal_can_transmit(&g_host, &bad, 5u) == MINI_ERR_INVAL);

                can_frame err_frame = tx;
                err_frame.can_id    = 0x123u | CAN_ERR_FLAG;
                check("CAN_ERR_FLAG rejected", hal_can_transmit(&g_host, &err_frame, 5u) == MINI_ERR_INVAL);

                check("invalid FIFO index rejected", hal_can_receive(&g_host, &rx, 5u, 5u) == MINI_ERR_INVAL);
                check("null TX frame rejected", hal_can_transmit(&g_host, nullptr, 5u) == MINI_ERR_INVAL);
            }

            void two_nodes()
            {
                hal_can_bus_config cfg1 = g_host.cfg;
                hal_can_bus_config cfg2 = g_host.cfg;
                can_frame          tx{};
                can_frame          rx{};

                MINI_IGNORE_RESULT(hal_can_hw_close(&g_host));
                cfg1.mode = 0u;
                check("FDCAN1 re-open normal mode",
                      (hal_can_bus_host_init(&g_host, 0, &cfg1) == MINI_OK) &&
                          (hal_can_hw_open(&g_host) == MINI_OK));

                cfg2.can  = kFdcan2;
                cfg2.mode = 0u;
                check("FDCAN2 init", hal_can_bus_host_init(&g_host2, 1, &cfg2) == MINI_OK);
                check("FDCAN2 open", hal_can_hw_open(&g_host2) == MINI_OK);

                check("disjoint message RAM slices",
                      (*mmio_reg(kFdcan1, 0xA0u) & 0xFFFCu) != (*mmio_reg(kFdcan2, 0xA0u) & 0xFFFCu));

                tx.can_id  = 0x321u;
                tx.can_dlc = 8u;
                for (std::uint32_t i = 0u; i < 8u; ++i)
                    tx.data[i] = static_cast<std::uint8_t>(0x10u + i);

                check("FDCAN1 -> Hub TX", hal_can_transmit(&g_host, &tx, 20u) == MINI_OK);
                check("FDCAN2 <- Hub RX", hal_can_receive(&g_host2, &rx, 0u, 20u) == MINI_OK);
                check_eq("cross-node ID=0x321", rx.can_id, 0x321u);
                check_eq("cross-node DLC=8", static_cast<std::uint32_t>(rx.can_dlc), 8u);
                check("cross-node payload match", (rx.data[0] == 0x10u) && (rx.data[7] == 0x17u));
                check("sender does not self-receive", hal_can_receive(&g_host, &rx, 0u, 5u) == MINI_ERR_TIMEOUT);

                tx.can_id  = 0x055u;
                tx.can_dlc = 2u;
                tx.data[0] = 0xDEu;
                tx.data[1] = 0xADu;

                check("FDCAN2 -> Hub TX", hal_can_transmit(&g_host2, &tx, 20u) == MINI_OK);
                check("FDCAN1 <- Hub RX", hal_can_receive(&g_host, &rx, 0u, 20u) == MINI_OK);
                check_eq("reverse ID=0x055", rx.can_id, 0x055u);
                check("reverse payload match", (rx.data[0] == 0xDEu) && (rx.data[1] == 0xADu));

                MINI_IGNORE_RESULT(hal_can_hw_close(&g_host2));
                MINI_IGNORE_RESULT(hal_can_hw_close(&g_host));
            }

            void close()
            {
                check("hw_close OK", hal_can_hw_close(&g_host) == MINI_OK);
                check("returned to INIT mode", (*mmio_reg(kFdcan1, kCccr) & kCccrInit) != 0u);
                check("bus_host_deinit OK", hal_can_bus_host_deinit(&g_host) == MINI_OK);
                check("bus_ready cleared", !g_host.bus_ready);
            }

            void guards()
            {
                check("null hw_open rejected", hal_can_hw_open(nullptr) == MINI_ERR_INVAL);
                check("null hw_close rejected", hal_can_hw_close(nullptr) == MINI_ERR_INVAL);
                check("null bus deinit rejected", hal_can_bus_host_deinit(nullptr) == MINI_ERR_INVAL);
            }
        };
    } // namespace hal_can_detail

    // Phase 07: I2C
    namespace hal_i2c_detail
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

                // 从机 API: 参数与自身地址校验 (不触发地址等待)
                hal_i2c_dev no_addr{};
                std::size_t got = 0u;
                no_addr.ctlr    = &g_host;
                check("slave_sync null dev rejected",
                      hal_i2c_slave_sync(nullptr, buf, buf, 1u, 5u) == MINI_ERR_INVAL);
                check("slave_sync zero len rejected",
                      hal_i2c_slave_sync(&g_dev, buf, buf, 0u, 5u) == MINI_ERR_INVAL);
                check("slave_sync no address rejected",
                      hal_i2c_slave_sync(&no_addr, buf, buf, 1u, 5u) == MINI_ERR_INVAL);
                check("slave_queue_tx null data rejected",
                      hal_i2c_slave_queue_tx(&g_dev, nullptr, 1u, 5u) == MINI_ERR_INVAL);
                check("slave_get_result null out rejected",
                      hal_i2c_slave_get_trans_result(&g_dev, nullptr, 1u, &got, 5u) ==
                          MINI_ERR_INVAL);
                check("slave_get_result zero cap rejected",
                      hal_i2c_slave_get_trans_result(&g_dev, buf, 0u, &got, 5u) == MINI_ERR_INVAL);
            }

            void close()
            {
                check("dev_hw_close OK", hal_i2c_dev_hw_close(&g_dev) == MINI_OK);
                check("bus_host_deinit OK", hal_i2c_bus_host_deinit(&g_host) == MINI_OK);
                check("CR1 PE cleared", (*mmio_reg(kI2c1, 0x00u) & 1u) == 0u);
            }
        };
    } // namespace hal_i2c_detail

    TestCase& hal_smoke_case() noexcept
    {
        static hal_smoke_detail::HalSmokeCase s_case;
        return s_case;
    }

    TestCase& hal_gpio_case() noexcept
    {
        static hal_gpio_detail::HalGpioCase s_case;
        return s_case;
    }

    TestCase& hal_uart_case() noexcept
    {
        static hal_uart_detail::HalUartCase s_case;
        return s_case;
    }

    TestCase& hal_spi_case() noexcept
    {
        static hal_spi_detail::HalSpiCase s_case;
        return s_case;
    }

    TestCase& hal_adc_case() noexcept
    {
        static hal_adc_detail::HalAdcCase s_case;
        return s_case;
    }

    TestCase& hal_can_case() noexcept
    {
        static hal_can_detail::HalCanCase s_case;
        return s_case;
    }

    TestCase& hal_i2c_case() noexcept
    {
        static hal_i2c_detail::HalI2cCase s_case;
        return s_case;
    }
} // namespace test
