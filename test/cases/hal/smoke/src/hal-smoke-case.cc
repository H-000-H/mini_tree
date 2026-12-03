/**
 * @file hal-smoke-case.cc
 * @brief Phase 00: 验证 GPIO / ADC / FDCAN 仿真寄存器基础响应
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "hal-smoke-case.hh"
#include "hw-spin.hh"

#include <cstdio>

namespace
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
} // namespace

namespace test
{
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

    TestCase& hal_smoke_case() noexcept
    {
        static HalSmokeCase s_case;
        return s_case;
    }
} // namespace test
