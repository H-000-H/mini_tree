/**
 * @file ch32_hal_dma.h
 * @brief CH32V307 HAL 内部共享 DMA 通道与时钟映射辅助
 * @note  CH32V307 的 DMA1(Ch1~7) / DMA2(Ch1~11) 通道寄存器间距不统一,
 *        统一由此头把 DTS 传入的 (dma_handle, dma_stream) 映射为 WCH SPL 通道指针与 AHB 时钟掩码。
 */

#ifndef CH32_HAL_DMA_H
#define CH32_HAL_DMA_H

#include "ch32v30x_dma.h"
#include "ch32v30x_rcc.h"
#include <stddef.h>
#include <stdint.h>

/* 按 DMA 控制器基址与通道号返回 CH32 SPL 通道寄存器指针 */
static inline DMA_Channel_TypeDef *ch32_dma_channel(uintptr_t dma_base, uint32_t channel)
{
	switch (dma_base)
	{
	case DMA1_BASE:
		switch (channel)
		{
		case 1U:
			return DMA1_Channel1;
		case 2U:
			return DMA1_Channel2;
		case 3U:
			return DMA1_Channel3;
		case 4U:
			return DMA1_Channel4;
		case 5U:
			return DMA1_Channel5;
		case 6U:
			return DMA1_Channel6;
		case 7U:
			return DMA1_Channel7;
		default:
			return NULL;
		}
	case DMA2_BASE:
		switch (channel)
		{
		case 1U:
			return DMA2_Channel1;
		case 2U:
			return DMA2_Channel2;
		case 3U:
			return DMA2_Channel3;
		case 4U:
			return DMA2_Channel4;
		case 5U:
			return DMA2_Channel5;
		case 6U:
			return DMA2_Channel6;
		case 7U:
			return DMA2_Channel7;
		case 8U:
			return DMA2_Channel8;
		case 9U:
			return DMA2_Channel9;
		case 10U:
			return DMA2_Channel10;
		case 11U:
			return DMA2_Channel11;
		default:
			return NULL;
		}
	default:
		return NULL;
	}
}

/* 按 DMA 控制器基址返回对应的 AHB 外设时钟位 */
static inline uint32_t ch32_dma_rcc(uintptr_t dma_base)
{
	switch (dma_base)
	{
	case DMA1_BASE:
		return RCC_AHBPeriph_DMA1;
	case DMA2_BASE:
		return RCC_AHBPeriph_DMA2;
	default:
		return 0U;
	}
}

/* 使能指定 DMA 控制器的 AHB 时钟 */
static inline void ch32_dma_clk_enable(uintptr_t dma_base)
{
	uint32_t clk = ch32_dma_rcc(dma_base);
	if (clk != 0U)
		RCC_AHBPeriphClockCmd(clk, ENABLE);
}

#endif /* CH32_HAL_DMA_H */
