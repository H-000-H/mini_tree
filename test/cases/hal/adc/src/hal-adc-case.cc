/**
 * @file hal-adc-case.cc
 * @brief Phase 05: ADC HAL 序列配置、轮询转换、通道裁剪与空指针守卫验证
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "hal-adc-case.hh"
#include "hal_adc.h"
#include "hw-spin.hh"

#include <cstdio>

namespace
{
    constexpr std::uintptr_t kAdc3       = 0x58026000u;
    constexpr std::uintptr_t kRccAhb4enr = 0x58024500u;

    constexpr std::uint32_t kAdcCr      = 0x08u;
    constexpr std::uint32_t kAdcCfgr    = 0x0Cu;
    constexpr std::uint32_t kAdcSqr1    = 0x30u;
    constexpr std::uint32_t kCrAden     = 1u << 28;
    constexpr std::uint32_t kCrAdstart  = 1u << 2;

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
} // namespace

namespace test
{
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

    TestCase& hal_adc_case() noexcept
    {
        static HalAdcCase s_case;
        return s_case;
    }
} // namespace test
