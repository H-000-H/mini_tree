/**
 * @file hal_platform_safety.c
 * @brief STM32F407ZGT6 平台安全硬件闭锁与 NMI 紧急标记强实现 (LL/CMSIS)
 *
 * +----------------------------------------------------------------------+
 * | HAL-Only: 无 VFS / 无 DTS (由安全停机与 BOD NMI 路径直接调用)        |
 * +----------------------------------------------------------------------+
 */
#include "hal_platform_safety.h"

#include "compiler_compat.h"
#include "stm32f4xx.h"
#include "stm32f4xx_ll_bus.h"
#include "stm32f4xx_ll_dma.h"
#include "stm32f4xx_ll_gpio.h"
#include "stm32f4xx_ll_pwr.h"
#include "stm32f4xx_ll_rtc.h"
#include "stm32f4xx_ll_tim.h"

#define F407_NMI_EMERGENCY_MAGIC 0x5A5A0F0FU

static void stop_timer_if_clocked(TIM_TypeDef *tim, uint32_t rcc_enr, uint32_t en_bit,
				  bool has_bdtr)
{
	if ((rcc_enr & en_bit) != 0U)
	{
		if (has_bdtr)
		{
			LL_TIM_DisableAllOutputs(tim);
		}
		LL_TIM_DisableCounter(tim);
		tim->CCER = 0U;
	}
}

/**
 * @brief 强制停止全芯片所有 PWM 输出
 * @note  平台内部约定:
 *        - 应做: 由板级安全停机在 hal_cpu_emergency_stop_all_cores() 之前调用; 立即关闭所有定时器主输出 (MOE/刹车/强制低阻态)。
 *        - 不应做: 不得仅停止计数而保留通道电平维持高有效; 不得释放/反初始化 GPIO 导致引脚悬空, 也不得等待周期结束。
 */
mt_err_t hal_pwm_force_stop_all(void)
{
	const uint32_t apb1 = RCC->APB1ENR;
	const uint32_t apb2 = RCC->APB2ENR;

	/* 高级定时器 (TIM1 / TIM8): 优先切断主输出 MOE + CCER + 停计数 */
	stop_timer_if_clocked(TIM1, apb2, RCC_APB2ENR_TIM1EN, true);
	stop_timer_if_clocked(TIM8, apb2, RCC_APB2ENR_TIM8EN, true);

	/* 通用定时器 (APB2: TIM9/10/11, APB1: TIM2/3/4/5/12/13/14) */
	stop_timer_if_clocked(TIM9, apb2, RCC_APB2ENR_TIM9EN, false);
	stop_timer_if_clocked(TIM10, apb2, RCC_APB2ENR_TIM10EN, false);
	stop_timer_if_clocked(TIM11, apb2, RCC_APB2ENR_TIM11EN, false);
	stop_timer_if_clocked(TIM2, apb1, RCC_APB1ENR_TIM2EN, false);
	stop_timer_if_clocked(TIM3, apb1, RCC_APB1ENR_TIM3EN, false);
	stop_timer_if_clocked(TIM4, apb1, RCC_APB1ENR_TIM4EN, false);
	stop_timer_if_clocked(TIM5, apb1, RCC_APB1ENR_TIM5EN, false);
	stop_timer_if_clocked(TIM12, apb1, RCC_APB1ENR_TIM12EN, false);
	stop_timer_if_clocked(TIM13, apb1, RCC_APB1ENR_TIM13EN, false);
	stop_timer_if_clocked(TIM14, apb1, RCC_APB1ENR_TIM14EN, false);

	return MINI_OK;
}

/**
 * @brief 锁死关键硬件外设 (安全停机路径)
 * @note  平台内部约定:
 *        - 应做: 由 safe_state 在置位进入标志与用户安全钩子之后调用; 直接在寄存器层面切断/锁定高危外设输出
 *          (如关闭使能、开启刹车/写保护锁)。
 *        - 不应做: 不得调用动态内存、日志阻塞输出、延时轮询或依赖调度器/中断驱动的原语 (此时系统可能已处于故障态)。
 */
mt_err_t hal_platform_critical_hardware_lock(void)
{
	const uint32_t ahb1 = RCC->AHB1ENR;
	const uint32_t apb1 = RCC->APB1ENR;

	MINI_IGNORE_RESULT(hal_pwm_force_stop_all());

	/* 停止所有活跃 DMA Stream */
	if ((ahb1 & RCC_AHB1ENR_DMA1EN) != 0U)
	{
		for (uint32_t s = LL_DMA_STREAM_0; s <= LL_DMA_STREAM_7; s++)
		{
			LL_DMA_DisableStream(DMA1, s);
		}
	}
	if ((ahb1 & RCC_AHB1ENR_DMA2EN) != 0U)
	{
		for (uint32_t s = LL_DMA_STREAM_0; s <= LL_DMA_STREAM_7; s++)
		{
			LL_DMA_DisableStream(DMA2, s);
		}
	}

	/* 若 DAC 已上电，强制拉低并关闭双通道输出 */
	if ((apb1 & RCC_APB1ENR_DACEN) != 0U)
	{
		DAC->CR &= ~(DAC_CR_EN1 | DAC_CR_EN2 | DAC_CR_DMAEN1 | DAC_CR_DMAEN2);
	}

	/* 若板载 LED (PC13 低电平亮) 时钟已开，点亮故障指示灯 */
	if ((ahb1 & RCC_AHB1ENR_GPIOCEN) != 0U)
	{
		GPIOC->BSRR = (uint32_t)LL_GPIO_PIN_13 << 16U;
	}

	return MINI_OK;
}

/**
 * @brief NMI/故障紧急标记
 * @note  平台内部约定:
 *        - 应做: 在 safe_state 流程末段原子/直写记录故障时间戳或状态标记到保留寄存器/备份域 (BKP/RTC)。
 *        - 不应做: 不得执行耗时擦写 Flash、打印阻塞串口日志、或任何可能再次触发异常的操作。
 */
void hal_platform_nmi_emergency_stamp(void)
{
	/* NMI 上下文严禁 printf / mutex / Flash 操作: 仅直写备份寄存器 + LED 寄存器 */
	LL_APB1_GRP1_EnableClock(LL_APB1_GRP1_PERIPH_PWR);
	LL_PWR_EnableBkUpAccess();
	LL_RTC_BAK_SetRegister(RTC, LL_RTC_BKP_DR0, F407_NMI_EMERGENCY_MAGIC);

	if ((RCC->AHB1ENR & RCC_AHB1ENR_GPIOCEN) != 0U)
	{
		GPIOC->BSRR = (uint32_t)LL_GPIO_PIN_13 << 16U;
	}
}
