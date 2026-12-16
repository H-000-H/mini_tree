/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file  f407_hal_common.h
 * @brief STM32F407ZGT6 板级 HAL 共用内联辅助 (LL 时钟/GPIO/DMA Stream 安全操作/时基)
 *
 * 集中修复 STM32F4 系列常见硬件坑:
 *   1. DMA Stream 关闭后必须等待 EN 位清零 (RM0090 要求), 否则重配 PAR/M0AR/NDTR 静默失效。
 *   2. DMA Stream 启动前必须清除全部 5 个标志位 (TC/HT/TE/DME/FE), 残留任一标志会阻止 Stream 启动。
 *   3. 所有轮询超时统一走 mini_time_ms(), 不再依赖 ST HAL SysTick 计数器。
 */
#ifndef F407_HAL_COMMON_H
#define F407_HAL_COMMON_H

#include "compiler_compat.h"
#include "mini_time.h"
#include "status.h"
#include "stm32f4xx.h"
#include "stm32f4xx_ll_bus.h"
#include "stm32f4xx_ll_dma.h"
#include "stm32f4xx_ll_gpio.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

#define F407_DMA_DISABLE_GUARD 100000U

	MINI_STATIC_INLINE uint32_t f407_time_ms(void)
	{
		return mini_time_ms();
	}

	MINI_STATIC_INLINE bool f407_timeout_expired(uint32_t start_ms, uint32_t timeout_ms)
	{
		return (uint32_t)(f407_time_ms() - start_ms) >= timeout_ms;
	}

	/**
 * @brief 使能 GPIO 端口时钟 (优先使用 DTS 传入的 clk_bus，0 时按端口基址自动推断)
 */
	MINI_STATIC_INLINE void f407_gpio_clk_enable(uintptr_t port, uint32_t clk_bus)
	{
		if (clk_bus != 0U)
		{
			LL_AHB1_GRP1_EnableClock(clk_bus);
			return;
		}

		switch (port)
		{
		case GPIOA_BASE:
			LL_AHB1_GRP1_EnableClock(LL_AHB1_GRP1_PERIPH_GPIOA);
			break;
		case GPIOB_BASE:
			LL_AHB1_GRP1_EnableClock(LL_AHB1_GRP1_PERIPH_GPIOB);
			break;
		case GPIOC_BASE:
			LL_AHB1_GRP1_EnableClock(LL_AHB1_GRP1_PERIPH_GPIOC);
			break;
		case GPIOD_BASE:
			LL_AHB1_GRP1_EnableClock(LL_AHB1_GRP1_PERIPH_GPIOD);
			break;
		case GPIOE_BASE:
			LL_AHB1_GRP1_EnableClock(LL_AHB1_GRP1_PERIPH_GPIOE);
			break;
		case GPIOF_BASE:
			LL_AHB1_GRP1_EnableClock(LL_AHB1_GRP1_PERIPH_GPIOF);
			break;
		case GPIOG_BASE:
			LL_AHB1_GRP1_EnableClock(LL_AHB1_GRP1_PERIPH_GPIOG);
			break;
		case GPIOH_BASE:
			LL_AHB1_GRP1_EnableClock(LL_AHB1_GRP1_PERIPH_GPIOH);
			break;
#ifdef GPIOI_BASE
		case GPIOI_BASE:
			LL_AHB1_GRP1_EnableClock(LL_AHB1_GRP1_PERIPH_GPIOI);
			break;
#endif
		default:
			break;
		}
	}

	/**
 * @brief 按 DMA 基址使能 DMA1/DMA2 时钟
 */
	MINI_STATIC_INLINE void f407_dma_clk_enable(uintptr_t dma_base)
	{
		if (dma_base == DMA1_BASE)
		{
			LL_AHB1_GRP1_EnableClock(LL_AHB1_GRP1_PERIPH_DMA1);
		}
		else if (dma_base == DMA2_BASE)
		{
			LL_AHB1_GRP1_EnableClock(LL_AHB1_GRP1_PERIPH_DMA2);
		}
	}

	/**
 * @brief 关闭 STM32F4 DMA Stream 并等待 EN 位清零 (RM0090 必须步骤)
 */
	MINI_STATIC_INLINE void f407_dma_disable_wait(DMA_TypeDef *dma, uint32_t stream)
	{
		uint32_t guard = F407_DMA_DISABLE_GUARD;
		if (!dma || stream > LL_DMA_STREAM_7)
		{
			return;
		}
		LL_DMA_DisableStream(dma, stream);
		while (LL_DMA_IsEnabledStream(dma, stream) != 0U)
		{
			if (--guard == 0U)
			{
				break;
			}
		}
	}

	/**
 * @brief 清除指定 DMA Stream 全部 5 个中断标志位 (TC / HT / TE / DME / FE)
 * @note  STM32F4 规定任一标志未清会导致 EnableStream 被硬件静默忽略
 */
	MINI_STATIC_INLINE void f407_dma_clear_all_flags(DMA_TypeDef *dma, uint32_t stream)
	{
		/* 每个 Stream 在 LIFCR(0..3) 或 HIFCR(4..7) 中占 6-bit 块: FE|res|DME|TE|HT|TC = 0x3D */
		static const uint8_t s_shift[4] = {0U, 6U, 16U, 22U};
		uint32_t	     mask;

		if (!dma || stream > LL_DMA_STREAM_7)
		{
			return;
		}

		mask = 0x3DU << s_shift[stream & 3U];
		if (stream < 4U)
		{
			dma->LIFCR = mask;
		}
		else
		{
			dma->HIFCR = mask;
		}
	}

	MINI_STATIC_INLINE void f407_dma_clear_tc(DMA_TypeDef *dma, uint32_t stream)
	{
		static void (*const s_clr[8])(DMA_TypeDef *) = {
			LL_DMA_ClearFlag_TC0, LL_DMA_ClearFlag_TC1, LL_DMA_ClearFlag_TC2,
			LL_DMA_ClearFlag_TC3, LL_DMA_ClearFlag_TC4, LL_DMA_ClearFlag_TC5,
			LL_DMA_ClearFlag_TC6, LL_DMA_ClearFlag_TC7};
		if (dma && stream <= LL_DMA_STREAM_7)
		{
			s_clr[stream](dma);
		}
	}

	MINI_STATIC_INLINE void f407_dma_clear_ht(DMA_TypeDef *dma, uint32_t stream)
	{
		static void (*const s_clr[8])(DMA_TypeDef *) = {
			LL_DMA_ClearFlag_HT0, LL_DMA_ClearFlag_HT1, LL_DMA_ClearFlag_HT2,
			LL_DMA_ClearFlag_HT3, LL_DMA_ClearFlag_HT4, LL_DMA_ClearFlag_HT5,
			LL_DMA_ClearFlag_HT6, LL_DMA_ClearFlag_HT7};
		if (dma && stream <= LL_DMA_STREAM_7)
		{
			s_clr[stream](dma);
		}
	}

	MINI_STATIC_INLINE bool f407_dma_is_active_tc(DMA_TypeDef *dma, uint32_t stream)
	{
		static uint32_t (*const s_chk[8])(DMA_TypeDef *) = {
			LL_DMA_IsActiveFlag_TC0, LL_DMA_IsActiveFlag_TC1, LL_DMA_IsActiveFlag_TC2,
			LL_DMA_IsActiveFlag_TC3, LL_DMA_IsActiveFlag_TC4, LL_DMA_IsActiveFlag_TC5,
			LL_DMA_IsActiveFlag_TC6, LL_DMA_IsActiveFlag_TC7};
		if (!dma || stream > LL_DMA_STREAM_7)
		{
			return false;
		}
		return s_chk[stream](dma) != 0U;
	}

	MINI_STATIC_INLINE bool f407_dma_is_active_te(DMA_TypeDef *dma, uint32_t stream)
	{
		static uint32_t (*const s_chk[8])(DMA_TypeDef *) = {
			LL_DMA_IsActiveFlag_TE0, LL_DMA_IsActiveFlag_TE1, LL_DMA_IsActiveFlag_TE2,
			LL_DMA_IsActiveFlag_TE3, LL_DMA_IsActiveFlag_TE4, LL_DMA_IsActiveFlag_TE5,
			LL_DMA_IsActiveFlag_TE6, LL_DMA_IsActiveFlag_TE7};
		if (!dma || stream > LL_DMA_STREAM_7)
		{
			return false;
		}
		return s_chk[stream](dma) != 0U;
	}

	/* 板级外设中断分发入口 (由各 hal_*.c 强实现, system_stm32f407.c 向量调用) */
	void f407_uart_irq_dispatch(uintptr_t uart_base);
	void f407_rtc_alarm_irq_dispatch(void);
	void f407_eth_irq_dispatch(void);

#ifdef __cplusplus
}
#endif

#endif /* F407_HAL_COMMON_H */
