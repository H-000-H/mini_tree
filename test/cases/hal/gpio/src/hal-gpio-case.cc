/**
 * @file hal-gpio-case.cc
 * @brief Phase 01: GPIO HAL 电平/模式/上下拉/速度/复用/空指针守卫验证
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "hal-gpio-case.hh"
#include "hal_gpio.h"
#include "hw-spin.hh"

#include <cstdio>

namespace
{
    constexpr std::uintptr_t kGpioA       = 0x58020000u;
    constexpr std::uintptr_t kGpioB       = 0x58020400u;
    constexpr std::uintptr_t kRccAhb4enr  = 0x58024500u;

    constexpr std::uint32_t kModer      = 0x00u;
    constexpr std::uint32_t kOtyper     = 0x04u;
    constexpr std::uint32_t kOspeedr    = 0x08u;
    constexpr std::uint32_t kPupdr      = 0x0Cu;
    constexpr std::uint32_t kOdr        = 0x14u;
    constexpr std::uint32_t kAfr0       = 0x20u;
    constexpr std::uint32_t kAfr1       = 0x24u;

    constexpr std::uint32_t kModeOutput = 1u;
    constexpr std::uint32_t kModeAf     = 2u;
    constexpr std::uint32_t kModeAnalog = 3u;
    constexpr std::uint32_t kPullDown   = 2u;

    inline std::uint32_t field2(std::uintptr_t base, std::uint32_t off, std::uint32_t idx) noexcept
    {
        return (*test::mmio_reg(base, off) >> (idx * 2u)) & 3u;
    }
} // namespace

namespace test
{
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
            pa5_.port        = kGpioA;
            pa5_.pin         = (1u << 5);
            pa5_.clk_bus     = kRccAhb4enr;
            pa5_.cfg.mode    = kModeOutput;
            pa5_.is_used     = true;

            pb14_ = hal_gpio_dev_t{};
            pb14_.port       = kGpioB;
            pb14_.pin        = (1u << 14);
            pb14_.clk_bus    = kRccAhb4enr;
            pb14_.cfg.mode   = kModeOutput;
            pb14_.is_used    = true;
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

    TestCase& hal_gpio_case() noexcept
    {
        static HalGpioCase s_case;
        return s_case;
    }
} // namespace test
