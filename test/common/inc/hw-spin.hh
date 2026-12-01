#ifndef TEST_COMMON_HW_SPIN_HH
#define TEST_COMMON_HW_SPIN_HH
/**
 * @file hw-spin.hh
 * @brief 基于 DWT CYCCNT 的硬件周期计数等待工具 (供看门狗/RTC 硬件走时验证使用)
 * @note  仅用于外设物理时钟推进观测 (LSI 32 kHz 日历步进与独立看门狗超时验证)。
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include <cstdint>

namespace test
{
    inline constexpr std::uintptr_t kDwtBaseAddr  = 0xE0001000u;
    inline constexpr std::uint32_t  kDwtCtrlOff   = 0x00u;
    inline constexpr std::uint32_t  kDwtCyccntOff = 0x04u;
    inline constexpr std::uint32_t  kCyclesPerMs  = 250000u;

    inline volatile std::uint32_t* mmio_reg(std::uintptr_t base, std::uint32_t off) noexcept
    {
        return reinterpret_cast<volatile std::uint32_t*>(base + off);
    }

    inline void dwt_enable() noexcept
    {
        *mmio_reg(kDwtBaseAddr, kDwtCtrlOff) |= 1u;
    }

    inline void hw_spin_ms(std::uint32_t ms) noexcept
    {
        dwt_enable();
        auto*               cyc   = mmio_reg(kDwtBaseAddr, kDwtCyccntOff);
        const std::uint32_t start = *cyc;
        const std::uint32_t span  = ms * kCyclesPerMs;
        std::uint32_t       idle  = 0u;

        while (static_cast<std::uint32_t>(*cyc - start) < span)
        {
            if (*cyc == start)
            {
                if (++idle > 200000u)
                {
                    for (volatile std::uint32_t i = 0u; i < ms * 2000u; ++i)
                    {
                    }
                    return;
                }
            }
            else
            {
                idle = 0u;
            }
        }
    }

    /**
     * @brief RAII 寄存器组快照守卫: 裸寄存器级 HAL 测试退出时恢复被测外设初始现场,
     *        避免干扰后续 VFS 层已 probe 设备的寄存器配置
     */
    struct AdcRegGuard
    {
        std::uintptr_t base;
        std::uint32_t  cr;
        std::uint32_t  cfgr;
        std::uint32_t  smpr1;
        std::uint32_t  smpr2;
        std::uint32_t  sqr1;

        explicit AdcRegGuard(std::uintptr_t adc_base) noexcept
            : base(adc_base)
            , cr(*mmio_reg(adc_base, 0x08u))
            , cfgr(*mmio_reg(adc_base, 0x0Cu))
            , smpr1(*mmio_reg(adc_base, 0x14u))
            , smpr2(*mmio_reg(adc_base, 0x18u))
            , sqr1(*mmio_reg(adc_base, 0x30u))
        {
        }

        ~AdcRegGuard() noexcept
        {
            *mmio_reg(base, 0x0Cu) = cfgr;
            *mmio_reg(base, 0x14u) = smpr1;
            *mmio_reg(base, 0x18u) = smpr2;
            *mmio_reg(base, 0x30u) = sqr1;
            if ((cr & (1u << 28)) != 0u)
                *mmio_reg(base, 0x08u) = (cr & ~(1u << 29)) | (1u << 28);
        }
    };
} // namespace test

#endif /* TEST_COMMON_HW_SPIN_HH */
