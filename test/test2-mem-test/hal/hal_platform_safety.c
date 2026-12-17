/**
 * @file hal_platform_safety.c
 * @brief STM32F103C8T6 平台安全停机 HAL (纯 LL / 寄存器直写)
 * @note  HAL-Only: 无 VFS / 无 DTS (由安全停机与 BOD NMI 路径直接调用)
 *        严禁动态内存 / printf / 延时 / RTOS 原语。
 *
 * +----------------------------------------------------------------------+
 * | HAL-Only: 无 VFS / 无 DTS (由安全停机与 BOD NMI 路径直接调用)        |
 * +----------------------------------------------------------------------+
 */

#include "hal_platform_safety.h"

#include "mini_time.h"
#include "status.h"
#include "stm32f1xx.h"
#include "stm32f1xx_ll_bus.h"
#include "stm32f1xx_ll_dma.h"
#include "stm32f1xx_ll_pwr.h"
#include "stm32f1xx_ll_tim.h"

#define SAFETY_NMI_MAGIC 0xDEADU

/**
 * @brief 强制停止全芯片所有 PWM 输出
 * @note  平台内部约定:
 *        - 应做: 由板级安全停机在 hal_cpu_emergency_stop_all_cores() 之前调用; 立即关闭所有定时器主输出 (MOE/刹车/强制低阻态)。
 *        - 不应做: 不得仅停止计数而保留通道电平维持高有效; 不得释放/反初始化 GPIO 导致引脚悬空, 也不得等待周期结束。
 */
mt_err_t hal_pwm_force_stop_all(void)
{
	/* 高级定时器 TIM1: 先关 MOE 切断互补输出，再停计数 */
	if (LL_APB2_GRP1_IsEnabledClock(LL_APB2_GRP1_PERIPH_TIM1))
	{
		LL_TIM_DisableAllOutputs(TIM1);
		LL_TIM_DisableCounter(TIM1);
	}

	/* 通用定时器 TIM2 / TIM3 / TIM4 */
	if (LL_APB1_GRP1_IsEnabledClock(LL_APB1_GRP1_PERIPH_TIM2))
		LL_TIM_DisableCounter(TIM2);
	if (LL_APB1_GRP1_IsEnabledClock(LL_APB1_GRP1_PERIPH_TIM3))
		LL_TIM_DisableCounter(TIM3);
	if (LL_APB1_GRP1_IsEnabledClock(LL_APB1_GRP1_PERIPH_TIM4))
		LL_TIM_DisableCounter(TIM4);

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
	(void)hal_pwm_force_stop_all();

	/* 暂停 DMA1 全部 7 个通道，阻止外设继续搬运 */
	if (LL_AHB1_GRP1_IsEnabledClock(LL_AHB1_GRP1_PERIPH_DMA1))
	{
		LL_DMA_DisableChannel(DMA1, LL_DMA_CHANNEL_1);
		LL_DMA_DisableChannel(DMA1, LL_DMA_CHANNEL_2);
		LL_DMA_DisableChannel(DMA1, LL_DMA_CHANNEL_3);
		LL_DMA_DisableChannel(DMA1, LL_DMA_CHANNEL_4);
		LL_DMA_DisableChannel(DMA1, LL_DMA_CHANNEL_5);
		LL_DMA_DisableChannel(DMA1, LL_DMA_CHANNEL_6);
		LL_DMA_DisableChannel(DMA1, LL_DMA_CHANNEL_7);
	}

	/* 锁定片内 Flash 写保护 */
	SET_BIT(FLASH->CR, FLASH_CR_LOCK);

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
	uint32_t ts = mini_time_ms();

	/* NMI 路径仅将故障魔数与毫秒时间戳直写备份域 BKP_DR1..DR3 */
	LL_APB1_GRP1_EnableClock(LL_APB1_GRP1_PERIPH_PWR | LL_APB1_GRP1_PERIPH_BKP);
	LL_PWR_EnableBkUpAccess();
	BKP->DR1 = SAFETY_NMI_MAGIC;
	BKP->DR2 = (uint16_t)(ts & 0xFFFFU);
	BKP->DR3 = (uint16_t)((ts >> 16) & 0xFFFFU);
}
