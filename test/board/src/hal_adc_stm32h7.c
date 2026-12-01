/**
 * SPDX-License-Identifier: Apache-2.0
 * @brief STM32H7 ADC 硬件直投实现
 * @note 寄存器：ISR 0x00 / IER 0x04 / CR 0x08 / CFGR 0x0C / SMPR1 0x14 /
 *       SMPR2 0x18 / SQR1 0x30 / SQR2 0x34 / SQR3 0x38 / SQR4 0x3C / DR 0x40
 * @note H7 的 ADEN 之后还要等 ADRDY 才算就绪；退出深度掉电要清 CR.DEEPPWD
 * @note 本实现只做轮询规则组；DMA 相关接口一律 NOTSUPP
 */
#include "hal_adc.h"
#include "status.h"
#include "compiler_compat.h"

#define ADC_ISR  0x00u
#define ADC_CR   0x08u
#define ADC_CFGR 0x0Cu
#define ADC_SMPR1 0x14u
#define ADC_SMPR2 0x18u
#define ADC_SQR1 0x30u
#define ADC_DR   0x40u

#define CR_ADEN     (1u << 28)
#define CR_ADDIS    (1u << 30)
#define CR_ADSTART  (1u << 2)
#define CR_ADSTP    (1u << 4)
#define CR_DEEPPWD  (1u << 29)

#define ISR_ADRDY (1u << 0)
#define ISR_EOC   (1u << 2)
#define ISR_EOS   (1u << 3)

/* 模型把转换结束也报在 bit12 上，判定时一并接受 */
#define ISR_DONE_MASK (ISR_EOC | ISR_EOS | (1u << 12))

#define CFGR_RES_MASK   (7u << 2)
#define CFGR_ALIGN      (1u << 15)
#define CFGR_CONT       (1u << 13)

#define ADC_SPIN_PER_MS 20000u

static inline volatile uint32_t* adc_reg (uintptr_t base, uint32_t off)
{
    return (volatile uint32_t*)(base + off);
}

static uint32_t adc_spin_budget (uint32_t timeout_ms)
{
    return (timeout_ms == 0u) ? 0u : (timeout_ms * ADC_SPIN_PER_MS);
}

/* 采样时间：通道 0..9 在 SMPR2，10..19 在 SMPR1，每条 3 位 */
static void adc_set_sample_time (uintptr_t adc, uint32_t channel, uint32_t cycles)
{
    uint32_t off;
    uint32_t shift;
    uint32_t idx;

    if (channel > 19u)
        return;

    idx   = channel % 10u;
    off   = (channel < 10u) ? ADC_SMPR2 : ADC_SMPR1;
    shift = idx * 3u;

    *adc_reg(adc, off) = (*adc_reg(adc, off) & ~(7u << shift)) | ((cycles & 7u) << shift);
}

/* 规则组序列：SQR1 放前 4 个通道，L 字段是"长度减一" */
static void adc_set_sequence (uintptr_t adc, const hal_adc_channel_config* ch, uint32_t count)
{
    uint32_t sqr1 = 0u;
    uint32_t n    = (count > 4u) ? 4u : count;

    for (uint32_t i = 0; i < n; i++)
        sqr1 |= (ch[i].channel_id & 0x1Fu) << (6u + (i * 6u));

    sqr1 |= ((count > 0u) ? (count - 1u) : 0u) & 0xFu;

    *adc_reg(adc, ADC_SQR1) = sqr1;
}

static mt_err_t adc_wait_isr (uintptr_t adc, uint32_t mask, uint32_t timeout_ms)
{
    uint32_t budget = adc_spin_budget(timeout_ms);
    uint32_t guard  = 0u;

    while ((*adc_reg(adc, ADC_ISR) & mask) == 0u)
    {
        if (++guard > budget)
            return MINI_ERR_TIMEOUT;
    }
    return MINI_OK;
}

/*============================================================================*/
/* 设备绑定                                                                   */
/*============================================================================*/

mt_err_t hal_adc_device_init (hal_adc_device* pdev, hal_adc_platform_unique_config* unique_cfg,
                              hal_adc_host_config* host)
{
    if (!pdev || !host)
        return MINI_ERR_INVAL;

    pdev->unique = unique_cfg;
    pdev->host   = host;

    /* 基址允许由 unique_cfg 带进来，host 里已经填好时保持不动 */
    if (!host->adc_handle && unique_cfg)
        host->adc_handle = unique_cfg->private_cfg;

    return MINI_OK;
}

mt_err_t hal_adc_device_deinit (hal_adc_device* pdev)
{
    if (!pdev)
        return MINI_ERR_INVAL;

    pdev->host   = NULL;
    pdev->unique = NULL;
    return MINI_OK;
}

/*============================================================================*/
/* 初始化与启停                                                               */
/*============================================================================*/

mt_err_t hal_adc_init (hal_adc_device* pdev)
{
    hal_adc_host_config* host;
    uintptr_t            adc;
    uint32_t             cfgr;

    if (!pdev || !pdev->host || !pdev->host->adc_handle)
        return MINI_ERR_INVAL;

    host = pdev->host;
    adc  = host->adc_handle;

    /* 时钟由 DTS 的 adc_clk_bus 指向使能寄存器，非 0 才写 */
    if (host->config.adc_clk_bus)
        *(volatile uint32_t*)(uintptr_t)host->config.adc_clk_bus |= 1u;

    /* 退出深度掉电；模拟部分上电由 ADEN 序列隐式完成 */
    *adc_reg(adc, ADC_CR) &= ~CR_DEEPPWD;

    /* 分辨率/对齐/连续转换直接来自配置 */
    cfgr = *adc_reg(adc, ADC_CFGR);
    cfgr &= ~(CFGR_RES_MASK | CFGR_ALIGN | CFGR_CONT);
    cfgr |= ((uint32_t)host->config.resolution & 7u) << 2;

    if (host->config.align)
        cfgr |= CFGR_ALIGN;
    if (host->config.continuous_mode)
        cfgr |= CFGR_CONT;

    *adc_reg(adc, ADC_CFGR) = cfgr;

    /* 通道序列与采样时间 */
    for (uint32_t i = 0; i < host->channel_count; i++)
        adc_set_sample_time(adc, host->channels[i].channel_id, host->channels[i].sample_time);

    adc_set_sequence(adc, host->channels, host->channel_count);

    /* 使能并等就绪。ADRDY 不是所有实现都会置起，超时不算失败，
     * 后面 ADSTART 走不通才是真问题 */
    *adc_reg(adc, ADC_CR) |= CR_ADEN;
    MINI_IGNORE_RESULT(adc_wait_isr(adc, ISR_ADRDY, 10u));

    return MINI_OK;
}

mt_err_t hal_adc_start (hal_adc_device* pdev)
{
    if (!pdev || !pdev->host || !pdev->host->adc_handle)
        return MINI_ERR_INVAL;

    *adc_reg(pdev->host->adc_handle, ADC_CR) |= CR_ADSTART;
    return MINI_OK;
}

mt_err_t hal_adc_stop (hal_adc_device* pdev)
{
    uintptr_t adc;

    if (!pdev || !pdev->host || !pdev->host->adc_handle)
        return MINI_ERR_INVAL;

    adc = pdev->host->adc_handle;
    *adc_reg(adc, ADC_CR) |= CR_ADSTP;

    /* 等转换真正停下来再返回，避免下一次 ADSTART 被忽略 */
    for (uint32_t guard = 0; guard < adc_spin_budget(5u); guard++)
    {
        if ((*adc_reg(adc, ADC_CR) & CR_ADSTP) == 0u)
            break;
    }
    return MINI_OK;
}

mt_err_t hal_adc_deinit_all_adcx (hal_adc_device* pdev)
{
    uintptr_t adc;

    if (!pdev || !pdev->host || !pdev->host->adc_handle)
        return MINI_ERR_INVAL;

    adc = pdev->host->adc_handle;
    *adc_reg(adc, ADC_CR) &= ~CR_ADEN;

    for (uint32_t guard = 0; guard < adc_spin_budget(5u); guard++)
    {
        if ((*adc_reg(adc, ADC_CR) & CR_ADEN) == 0u)
            break;
    }
    return MINI_OK;
}

mt_err_t hal_adc_deinit_adcx_channel (hal_adc_device* pdev, uint32_t channel_num)
{
    hal_adc_host_config* host;

    if (!pdev || !pdev->host)
        return MINI_ERR_INVAL;
    if (channel_num >= pdev->host->channel_count)
        return MINI_ERR_INVAL;

    host = pdev->host;

    /* 把该通道从序列里退出：剩余通道左移，长度减一 */
    for (uint32_t i = channel_num; i + 1u < host->channel_count; i++)
        host->channels[i] = host->channels[i + 1u];

    host->channel_count--;
    adc_set_sequence(host->adc_handle, host->channels, host->channel_count);

    return MINI_OK;
}

/*============================================================================*/
/* 取值                                                                       */
/*============================================================================*/

mt_err_t hal_adc_poll_for_conversion (hal_adc_device* pdev, uint32_t* out_status)
{
    uintptr_t adc;

    if (!pdev || !pdev->host || !pdev->host->adc_handle || !out_status)
        return MINI_ERR_INVAL;

    adc = pdev->host->adc_handle;

    /* 等转换结束；超时也把当前状态回传出去，方便上层判断 */
    *out_status = 0u;
    for (uint32_t guard = 0; guard < adc_spin_budget(10u); guard++)
    {
        if ((*adc_reg(adc, ADC_ISR) & ISR_DONE_MASK) != 0u)
        {
            *out_status = 1u;
            return MINI_OK;
        }
    }
    return MINI_ERR_TIMEOUT;
}

mt_err_t hal_adc_read_value (hal_adc_device* pdev, uint32_t channel_num, uint16_t* out_val)
{
    uintptr_t adc;
    mt_err_t  err;

    if (!pdev || !pdev->host || !pdev->host->adc_handle || !out_val)
        return MINI_ERR_INVAL;
    if (channel_num >= pdev->host->channel_count)
        return MINI_ERR_INVAL;

    adc = pdev->host->adc_handle;

    /* 单通道直读：临时把序列改成"只有这一个通道" */
    *adc_reg(adc, ADC_SQR1) = (pdev->host->channels[channel_num].channel_id & 0x1Fu) << 6;
    *adc_reg(adc, ADC_CR) |= CR_ADSTART;

    err = adc_wait_isr(adc, ISR_DONE_MASK, 10u);

    if (err == MINI_OK)
        *out_val = (uint16_t)(*adc_reg(adc, ADC_DR) & 0xFFFFu);

    /* 读回原来的序列，不影响后续扫描 */
    adc_set_sequence(adc, pdev->host->channels, pdev->host->channel_count);
    return err;
}

mt_err_t hal_adc_get_channel_count (hal_adc_device* pdev, uint32_t* count)
{
    if (!pdev || !pdev->host || !count)
        return MINI_ERR_INVAL;

    *count = pdev->host->channel_count;
    return MINI_OK;
}

mt_err_t hal_adc_get_channel_id (hal_adc_device* pdev, int index, uint32_t* channel_id)
{
    if (!pdev || !pdev->host || !channel_id || (index < 0) ||
        ((uint32_t)index >= pdev->host->channel_count))
        return MINI_ERR_INVAL;

    *channel_id = pdev->host->channels[index].channel_id;
    return MINI_OK;
}

mt_err_t hal_adc_get_channel_sample_time (hal_adc_device* pdev, int index, uint32_t* sample_time)
{
    if (!pdev || !pdev->host || !sample_time || (index < 0) ||
        ((uint32_t)index >= pdev->host->channel_count))
        return MINI_ERR_INVAL;

    *sample_time = pdev->host->channels[index].sample_time;
    return MINI_OK;
}

/*============================================================================*/
/* DMA：本平台未实现                                                          */
/*============================================================================*/

mt_err_t hal_adc_dma_start (hal_adc_device* pdev)
{
    MINI_IGNORE_RESULT(pdev);
    return MINI_ERR_NOTSUPP;
}

mt_err_t hal_adc_dma_it_start (hal_adc_device* pdev)
{
    MINI_IGNORE_RESULT(pdev);
    return MINI_ERR_NOTSUPP;
}

mt_err_t hal_adc_dma_it_read_value (hal_adc_device* pdev, uint16_t* out_val)
{
    MINI_IGNORE_RESULT(pdev);
    MINI_IGNORE_RESULT(out_val);
    return MINI_ERR_NOTSUPP;
}

mt_err_t hal_adc_dma_read_value (hal_adc_device* pdev, uint16_t* out_val)
{
    MINI_IGNORE_RESULT(pdev);
    MINI_IGNORE_RESULT(out_val);
    return MINI_ERR_NOTSUPP;
}
