/**
 * SPDX-License-Identifier: Apache-2.0
 * @brief STM32H7 定时器硬件直投实现（时基 + PWM 输出比较）
 * @note 寄存器：CR1 0x00 / DIER 0x0C / SR 0x10 / EGR 0x14 / CCMR1 0x18 /
 *       CCMR2 0x1C / CCER 0x20 / CNT 0x24 / PSC 0x28 / ARR 0x2C /
 *       CCR1 0x34 / CCR2 0x38 / CCR3 0x3C / CCR4 0x40
 * @note 只实现时基与 PWM 输出比较；输入捕获 / 编码器 / Hall 按约定返回 NOTSUPP
 */
#include "compiler_compat.h"
#include "hal_tim.h"
#include "status.h"

#define TIM_CR1   0x00u
#define TIM_DIER  0x0Cu
#define TIM_SR    0x10u
#define TIM_EGR   0x14u
#define TIM_CCMR1 0x18u
#define TIM_CCMR2 0x1Cu
#define TIM_CCER  0x20u
#define TIM_CNT   0x24u
#define TIM_PSC   0x28u
#define TIM_ARR   0x2Cu

#define CR1_CEN   (1u << 0)
#define CR1_ARPE  (1u << 7)

#define EGR_UG    (1u << 0)

#define CCER_CC1E (1u << 0)
#define CCER_CC2E (1u << 4)
#define CCER_CC3E (1u << 8)
#define CCER_CC4E (1u << 12)

/* 定时器内核时钟：H7 上 TIM 挂在 APB 定时器时钟上，测试平台按 200 MHz 算 */
#ifndef HAL_TIM_CLK_HZ
#define HAL_TIM_CLK_HZ 250000000u
#endif

static inline volatile uint32_t* tim_reg (uintptr_t base, uint32_t off)
{
    return (volatile uint32_t*)(base + off);
}

/* 通道号从 0 开始，对应 CCR1..CCR4 与 CCER 的 4 位一组 */
static uint32_t tim_ccr_off (uint32_t channel)
{
    static const uint32_t kOff[4] = { 0x34u, 0x38u, 0x3Cu, 0x40u };

    return kOff[(channel < 4u) ? channel : 0u];
}

static uint32_t tim_ccer_bit (uint32_t channel)
{
    static const uint32_t kBit[4] = { CCER_CC1E, CCER_CC2E, CCER_CC3E, CCER_CC4E };

    return kBit[(channel < 4u) ? channel : 0u];
}

/* CCMR1 管通道 0/1，CCMR2 管通道 2/3；每个通道占低 8 位或高 8 位 */
static void tim_set_pwm_mode (uintptr_t base, uint32_t channel)
{
    const uint32_t reg_off = (channel < 2u) ? TIM_CCMR1 : TIM_CCMR2;
    const uint32_t shift   = ((channel % 2u) == 0u) ? 0u : 8u;
    uint32_t       val     = *tim_reg(base, reg_off);

    val &= ~(0xFFu << shift);
    /* OCxM = 110 (PWM 模式 1) 且 OCxPE = 1 (预装载使能) */
    val |= ((0x6u << 4) | (1u << 3)) << shift;

    *tim_reg(base, reg_off) = val;
}

mt_err_t hal_tim_device_init (hal_tim_device* pdev, hal_tim_platform_unique_config* unique,
                              hal_tim_host_config* host)
{
    if (!pdev || !host)
        return MINI_ERR_INVAL;

    pdev->host   = host;
    pdev->unique = unique;

    return MINI_OK;
}

mt_err_t hal_tim_device_deinit (hal_tim_device* pdev)
{
    if (!pdev)
        return MINI_ERR_INVAL;

    pdev->host   = NULL;
    pdev->unique = NULL;

    return MINI_OK;
}

/* TIM2..TIM7 在 APB1LENR 的 bit0..5，TIM12..14 在 bit6..8；这里按实例号算 */
static void tim_clock_enable (const hal_tim_host_config* host)
{
    uintptr_t base;
    uint32_t  bit;
    uint32_t  reg_off;

    if (!host->clk_periph || !host->tim_handle)
        return;

    base = host->tim_handle;
    if (base < 0x40000000u)
        return;

    bit = (uint32_t)((base - 0x40000000u) / 0x400u);
    if (bit > 13u)
        return;

    /* clk_periph 传的是 RCC 基址，APB1LENR 在 +0xE0 */
    reg_off = 0xE0u;
    *(volatile uint32_t*)(host->clk_periph + reg_off) |= (1u << bit);
}

mt_err_t hal_tim_open (hal_tim_device* pdev)
{
    uintptr_t base;

    if (!pdev || !pdev->host || !pdev->host->tim_handle)
        return MINI_ERR_INVAL;

    tim_clock_enable(pdev->host);
    base = pdev->host->tim_handle;

    *tim_reg(base, TIM_PSC) = pdev->host->base.prescaler;
    *tim_reg(base, TIM_ARR) = pdev->host->base.autoreload ? pdev->host->base.autoreload : 0xFFFFu;
    *tim_reg(base, TIM_CR1) |= CR1_ARPE;
    *tim_reg(base, TIM_EGR)  = EGR_UG; /* 立刻把 PSC/ARR 载入影子寄存器 */

    return MINI_OK;
}

mt_err_t hal_tim_close (hal_tim_device* pdev)
{
    if (!pdev || !pdev->host || !pdev->host->tim_handle)
        return MINI_ERR_INVAL;

    *tim_reg(pdev->host->tim_handle, TIM_CR1) &= ~CR1_CEN;

    return MINI_OK;
}

mt_err_t hal_tim_force_stop (hal_tim_device* pdev)
{
    return hal_tim_close(pdev);
}

mt_err_t hal_tim_pwm_update (hal_tim_device* pdev, uint32_t channel, uint32_t frequency,
                             uint32_t duty)
{
    uintptr_t base;
    uint32_t  arr;
    uint32_t  ccr;

    if (!pdev || !pdev->host || !pdev->host->tim_handle || (channel > 3u))
        return MINI_ERR_INVAL;

    base = pdev->host->tim_handle;
    arr  = (frequency == 0u) ? 0xFFFFu : ((HAL_TIM_CLK_HZ / frequency) - 1u);
    if (arr > 0xFFFFu)
        arr = 0xFFFFu;

    if (duty > 100u)
        duty = 100u;
    ccr = ((arr + 1u) * duty) / 100u;

    tim_set_pwm_mode(base, channel);

    *tim_reg(base, TIM_ARR)          = arr;
    *tim_reg(base, tim_ccr_off(channel)) = ccr;
    *tim_reg(base, TIM_CCER)        |= tim_ccer_bit(channel);
    *tim_reg(base, TIM_CR1)         |= CR1_CEN;

    return MINI_OK;
}

mt_err_t hal_tim_interrupt_config (hal_tim_device* pdev, uint32_t interrupt_config)
{
    if (!pdev || !pdev->host || !pdev->host->tim_handle)
        return MINI_ERR_INVAL;

    *tim_reg(pdev->host->tim_handle, TIM_DIER) = interrupt_config;

    return MINI_OK;
}

mt_err_t hal_tim_get_counter (const hal_tim_device* pdev, uint32_t* value)
{
    if (!pdev || !pdev->host || !pdev->host->tim_handle || !value)
        return MINI_ERR_INVAL;

    *value = *tim_reg(pdev->host->tim_handle, TIM_CNT);

    return MINI_OK;
}

mt_err_t hal_tim_set_counter (hal_tim_device* pdev, uint32_t value)
{
    if (!pdev || !pdev->host || !pdev->host->tim_handle)
        return MINI_ERR_INVAL;

    *tim_reg(pdev->host->tim_handle, TIM_CNT) = value;

    return MINI_OK;
}

mt_err_t hal_tim_set_autoreload (hal_tim_device* pdev, uint32_t value)
{
    if (!pdev || !pdev->host || !pdev->host->tim_handle)
        return MINI_ERR_INVAL;

    *tim_reg(pdev->host->tim_handle, TIM_ARR) = value;

    return MINI_OK;
}

mt_err_t hal_tim_get_autoreload (const hal_tim_device* pdev, uint32_t* value)
{
    if (!pdev || !pdev->host || !pdev->host->tim_handle || !value)
        return MINI_ERR_INVAL;

    *value = *tim_reg(pdev->host->tim_handle, TIM_ARR);

    return MINI_OK;
}

mt_err_t hal_tim_get_capture_value (const hal_tim_device* pdev, uint32_t channel,
                                    uint32_t* value)
{
    if (!pdev || !pdev->host || !pdev->host->tim_handle || !value || (channel > 3u))
        return MINI_ERR_INVAL;

    *value = *tim_reg(pdev->host->tim_handle, tim_ccr_off(channel));

    return MINI_OK;
}

/* 编码器 / Hall 需要 SMCR 与从模式配置，测试平台不接这两种传感器 */
mt_err_t hal_tim_encoder_start (hal_tim_device* pdev, uint32_t encoder_mode)
{
    MINI_IGNORE_RESULT(pdev);
    MINI_IGNORE_RESULT(encoder_mode);

    return MINI_ERR_NOTSUPP;
}

mt_err_t hal_tim_get_encoder_value (const hal_tim_device* pdev, uint32_t* value)
{
    MINI_IGNORE_RESULT(pdev);
    MINI_IGNORE_RESULT(value);

    return MINI_ERR_NOTSUPP;
}

mt_err_t hal_tim_hall_start (hal_tim_device* pdev)
{
    MINI_IGNORE_RESULT(pdev);

    return MINI_ERR_NOTSUPP;
}

mt_err_t hal_tim_get_hall_value (const hal_tim_device* pdev, uint32_t* value)
{
    MINI_IGNORE_RESULT(pdev);
    MINI_IGNORE_RESULT(value);

    return MINI_ERR_NOTSUPP;
}
