/**
 * SPDX-License-Identifier: Apache-2.0
 * @brief STM32H7 DAC 软件模拟实现
 * @note 仿真平台没有 DAC 模型（写寄存器不会落地），所以输出值由本层影子寄存器保存：
 *       写进去什么，读回来就是什么；同时仍按要求访问 DHR/DOR 寄存器，
 *       真机上这份代码可以直接换成真实寄存器读写
 */
#include "compiler_compat.h"
#include "hal_dac.h"
#include "status.h"

#define DAC_CR     0x00u
#define DAC_SWTRGR 0x04u
#define DAC_DHR12R1 0x08u
#define DAC_DHR12R2 0x14u
#define DAC_DOR1   0x2Cu
#define DAC_DOR2   0x30u

#define CR_EN1 (1u << 0)
#define CR_EN2 (1u << 16)
#define SWTRGR_SWTRIG1 (1u << 0)
#define SWTRGR_SWTRIG2 (1u << 1)

/* 影子寄存器：按通道保存最近一次写入的输出码 */
static uint32_t s_shadow[2];
static uint8_t  s_running[2];

static inline volatile uint32_t* dac_reg (uintptr_t base, uint32_t off)
{
    return (volatile uint32_t*)(base + off);
}

static uint32_t dac_channel_index (const hal_dac_device* pdev)
{
    return (pdev->host->config.channel == 2u) ? 1u : 0u;
}

mt_err_t hal_dac_device_init (hal_dac_device* pdev, hal_dac_host_config* host_cfg,
                              hal_dac_platform_unique_config* unique_cfg)
{
    if (!pdev || !host_cfg)
        return MINI_ERR_INVAL;

    pdev->host   = host_cfg;
    pdev->unique = unique_cfg;

    return MINI_OK;
}

mt_err_t hal_dac_init (hal_dac_device* pdev)
{
    uint32_t ch;

    if (!pdev || !pdev->host || !pdev->host->dac_handle)
        return MINI_ERR_INVAL;

    ch             = dac_channel_index(pdev);
    s_shadow[ch]   = 0u;
    s_running[ch]  = 1u;

    *dac_reg(pdev->host->dac_handle, DAC_CR) |= (ch == 0u) ? CR_EN1 : CR_EN2;

    return MINI_OK;
}

mt_err_t hal_dac_close (hal_dac_device* pdev)
{
    uint32_t ch;

    if (!pdev || !pdev->host || !pdev->host->dac_handle)
        return MINI_ERR_INVAL;

    ch            = dac_channel_index(pdev);
    s_running[ch] = 0u;

    *dac_reg(pdev->host->dac_handle, DAC_CR) &= ~((ch == 0u) ? CR_EN1 : CR_EN2);

    return MINI_OK;
}

mt_err_t hal_dac_set_value (hal_dac_device* pdev, uint32_t value)
{
    uint32_t ch;
    uint32_t reg_off;

    if (!pdev || !pdev->host || !pdev->host->dac_handle)
        return MINI_ERR_INVAL;

    ch       = dac_channel_index(pdev);
    reg_off  = (ch == 0u) ? DAC_DHR12R1 : DAC_DHR12R2;
    value   &= 0xFFFu; /* 12 位右对齐 */

    s_shadow[ch] = value;

    *dac_reg(pdev->host->dac_handle, reg_off) = value;

    return MINI_OK;
}

mt_err_t hal_dac_get_value (hal_dac_device* pdev, uint32_t* value)
{
    if (!pdev || !pdev->host || !value)
        return MINI_ERR_INVAL;

    *value = s_shadow[dac_channel_index(pdev)];

    return MINI_OK;
}

mt_err_t hal_dac_start (hal_dac_device* pdev)
{
    uint32_t ch;

    if (!pdev || !pdev->host || !pdev->host->dac_handle)
        return MINI_ERR_INVAL;

    ch            = dac_channel_index(pdev);
    s_running[ch] = 1u;

    /* 软件触发一次转换，输出影子值 */
    *dac_reg(pdev->host->dac_handle, DAC_SWTRGR) = (ch == 0u) ? SWTRGR_SWTRIG1 : SWTRGR_SWTRIG2;
    *dac_reg(pdev->host->dac_handle, (ch == 0u) ? DAC_DOR1 : DAC_DOR2) = s_shadow[ch];

    return MINI_OK;
}

mt_err_t hal_dac_pause (hal_dac_device* pdev)
{
    if (!pdev || !pdev->host)
        return MINI_ERR_INVAL;

    s_running[dac_channel_index(pdev)] = 0u;

    return MINI_OK;
}

mt_err_t hal_dac_base_pause (hal_dac_device* pdev)
{
    return hal_dac_pause(pdev);
}

mt_err_t hal_dac_dma_pause (hal_dac_device* pdev)
{
    MINI_IGNORE_RESULT(pdev);

    return MINI_ERR_NOTSUPP;
}

mt_err_t hal_dac_resume (hal_dac_device* pdev)
{
    if (!pdev || !pdev->host)
        return MINI_ERR_INVAL;

    s_running[dac_channel_index(pdev)] = 1u;

    return MINI_OK;
}

mt_err_t hal_dac_stop_dma (hal_dac_device* pdev)
{
    MINI_IGNORE_RESULT(pdev);

    return MINI_ERR_NOTSUPP;
}

mt_err_t hal_dac_base_stop (hal_dac_device* pdev)
{
    if (!pdev || !pdev->host)
        return MINI_ERR_INVAL;

    s_running[dac_channel_index(pdev)] = 0u;

    return MINI_OK;
}

mt_err_t hal_dac_force_stop (hal_dac_device* pdev)
{
    return hal_dac_base_stop(pdev);
}

mt_err_t hal_dac_get_dma_progress (hal_dac_device* pdev, uint32_t* progress)
{
    MINI_IGNORE_RESULT(pdev);
    MINI_IGNORE_RESULT(progress);

    return MINI_ERR_NOTSUPP;
}

mt_err_t hal_dac_write_dma_buffer (hal_dac_device* pdev, const uint16_t* data, uint32_t len)
{
    MINI_IGNORE_RESULT(pdev);
    MINI_IGNORE_RESULT(data);
    MINI_IGNORE_RESULT(len);

    return MINI_ERR_NOTSUPP;
}
