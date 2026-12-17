/**
 * @file f103_hal_common.h
 * @brief STM32F103C8T6 HAL 公共 LL 辅助 (GPIO 引脚格式兼容 / RCC 时钟 / AFIO 重映射 / DMA1 通道)
 */

#ifndef F103_HAL_COMMON_H
#define F103_HAL_COMMON_H

#include "stm32f1xx.h"
#include "stm32f1xx_ll_bus.h"
#include "stm32f1xx_ll_dma.h"
#include "stm32f1xx_ll_gpio.h"
#include <stdint.h>

/**
 * @brief 将引脚值统一转换为 STM32F1 LL 复合引脚宏 (LL_GPIO_PIN_x)
 * @note  单脚普通位掩码 (0x0001..0x8000, 仅 1 位为 1) 与 LL_GPIO_PIN_0..15 (至少 2 位为 1)
 *        在数值上完全不相交，故可无歧义同时兼容两种 DTS 写法。
 */
static inline uint32_t f103_gpio_to_ll_pin(uint32_t pin)
{
	static const uint32_t ll_pins[16] = {
		LL_GPIO_PIN_0,	LL_GPIO_PIN_1,	LL_GPIO_PIN_2,	LL_GPIO_PIN_3,
		LL_GPIO_PIN_4,	LL_GPIO_PIN_5,	LL_GPIO_PIN_6,	LL_GPIO_PIN_7,
		LL_GPIO_PIN_8,	LL_GPIO_PIN_9,	LL_GPIO_PIN_10, LL_GPIO_PIN_11,
		LL_GPIO_PIN_12, LL_GPIO_PIN_13, LL_GPIO_PIN_14, LL_GPIO_PIN_15,
	};

	if (pin == 0U)
		return 0U;

	/* 普通单脚位掩码 (1U << 0..15) */
	if ((pin <= 0x8000U) && ((pin & (pin - 1U)) == 0U))
	{
		uint32_t idx = (uint32_t)__builtin_ctz(pin);
		return ll_pins[idx];
	}

	/* 已是 STM32F1 LL_GPIO_PIN_x 复合值 */
	return pin;
}

/**
 * @brief 开启 GPIO 端口对应的 APB2 时钟 (优先按 port 地址自动推导，兼容显式 clk 掩码)
 */
static inline void f103_gpio_enable_clk(uintptr_t port, uint32_t clk_mask)
{
	if (clk_mask != 0U)
	{
		LL_APB2_GRP1_EnableClock(clk_mask);
		return;
	}
	if (port == (uintptr_t)GPIOA)
		LL_APB2_GRP1_EnableClock(LL_APB2_GRP1_PERIPH_GPIOA);
	else if (port == (uintptr_t)GPIOB)
		LL_APB2_GRP1_EnableClock(LL_APB2_GRP1_PERIPH_GPIOB);
	else if (port == (uintptr_t)GPIOC)
		LL_APB2_GRP1_EnableClock(LL_APB2_GRP1_PERIPH_GPIOC);
	else if (port == (uintptr_t)GPIOD)
		LL_APB2_GRP1_EnableClock(LL_APB2_GRP1_PERIPH_GPIOD);
}

/**
 * @brief 应用 F1 AFIO_MAPR 重映射位掩码 (af == 0 跳过)
 */
static inline void f103_afio_apply_remap(uint32_t af_mapr_bits)
{
	if (af_mapr_bits == 0U)
		return;
	LL_APB2_GRP1_EnableClock(LL_APB2_GRP1_PERIPH_AFIO);
	SET_BIT(AFIO->MAPR, af_mapr_bits);
}

/**
 * @brief 将 DMA1 通道号 (1..7) 或 DMA1_Channelx 基址转换为 LL_DMA_CHANNEL_x (1..7)
 */
static inline uint32_t f103_dma1_resolve_channel(uintptr_t stream_or_ch)
{
	if ((stream_or_ch >= 1U) && (stream_or_ch <= 7U))
		return (uint32_t)stream_or_ch;
	if (stream_or_ch == (uintptr_t)DMA1_Channel1)
		return LL_DMA_CHANNEL_1;
	if (stream_or_ch == (uintptr_t)DMA1_Channel2)
		return LL_DMA_CHANNEL_2;
	if (stream_or_ch == (uintptr_t)DMA1_Channel3)
		return LL_DMA_CHANNEL_3;
	if (stream_or_ch == (uintptr_t)DMA1_Channel4)
		return LL_DMA_CHANNEL_4;
	if (stream_or_ch == (uintptr_t)DMA1_Channel5)
		return LL_DMA_CHANNEL_5;
	if (stream_or_ch == (uintptr_t)DMA1_Channel6)
		return LL_DMA_CHANNEL_6;
	if (stream_or_ch == (uintptr_t)DMA1_Channel7)
		return LL_DMA_CHANNEL_7;
	return 0U;
}

static inline uint32_t f103_dma1_is_tc(uint32_t ch)
{
	switch (ch)
	{
	case LL_DMA_CHANNEL_1:
		return LL_DMA_IsActiveFlag_TC1(DMA1);
	case LL_DMA_CHANNEL_2:
		return LL_DMA_IsActiveFlag_TC2(DMA1);
	case LL_DMA_CHANNEL_3:
		return LL_DMA_IsActiveFlag_TC3(DMA1);
	case LL_DMA_CHANNEL_4:
		return LL_DMA_IsActiveFlag_TC4(DMA1);
	case LL_DMA_CHANNEL_5:
		return LL_DMA_IsActiveFlag_TC5(DMA1);
	case LL_DMA_CHANNEL_6:
		return LL_DMA_IsActiveFlag_TC6(DMA1);
	case LL_DMA_CHANNEL_7:
		return LL_DMA_IsActiveFlag_TC7(DMA1);
	default:
		return 0U;
	}
}

static inline uint32_t f103_dma1_is_te(uint32_t ch)
{
	switch (ch)
	{
	case LL_DMA_CHANNEL_1:
		return LL_DMA_IsActiveFlag_TE1(DMA1);
	case LL_DMA_CHANNEL_2:
		return LL_DMA_IsActiveFlag_TE2(DMA1);
	case LL_DMA_CHANNEL_3:
		return LL_DMA_IsActiveFlag_TE3(DMA1);
	case LL_DMA_CHANNEL_4:
		return LL_DMA_IsActiveFlag_TE4(DMA1);
	case LL_DMA_CHANNEL_5:
		return LL_DMA_IsActiveFlag_TE5(DMA1);
	case LL_DMA_CHANNEL_6:
		return LL_DMA_IsActiveFlag_TE6(DMA1);
	case LL_DMA_CHANNEL_7:
		return LL_DMA_IsActiveFlag_TE7(DMA1);
	default:
		return 0U;
	}
}

static inline void f103_dma1_clear_flags(uint32_t ch)
{
	switch (ch)
	{
	case LL_DMA_CHANNEL_1:
		LL_DMA_ClearFlag_GI1(DMA1);
		break;
	case LL_DMA_CHANNEL_2:
		LL_DMA_ClearFlag_GI2(DMA1);
		break;
	case LL_DMA_CHANNEL_3:
		LL_DMA_ClearFlag_GI3(DMA1);
		break;
	case LL_DMA_CHANNEL_4:
		LL_DMA_ClearFlag_GI4(DMA1);
		break;
	case LL_DMA_CHANNEL_5:
		LL_DMA_ClearFlag_GI5(DMA1);
		break;
	case LL_DMA_CHANNEL_6:
		LL_DMA_ClearFlag_GI6(DMA1);
		break;
	case LL_DMA_CHANNEL_7:
		LL_DMA_ClearFlag_GI7(DMA1);
		break;
	default:
		break;
	}
}

#endif /* F103_HAL_COMMON_H */
