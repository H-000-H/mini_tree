/**
 * @file hal_platform_safety.c
 * @brief CH32V307 平台安全 HAL (硬件闭锁 / PWM 急停 / NMI 备份域标记)
 * @note  CH32V307 移植要点:
 *        - 安全路径严禁动态内存/printf/延时/RTOS API: 仅查 RCC 时钟使能位后直关 TIM/MOE、DAC、DMA、Flash
 *        - NMI 标记写入 BKP_DR1(0xDEAD) 与 BKP_DR2/DR3(mini_time_ms 时间戳)
 *
 * +----------------------------------------------------------------------+
 * | HAL-Only: 无 VFS / 无 DTS (由安全停机与 BOD NMI 路径直接调用)        |
 * +----------------------------------------------------------------------+
 */

#include "hal_platform_safety.h"

#include "ch32v30x_bkp.h"
#include "ch32v30x_dac.h"
#include "ch32v30x_dma.h"
#include "ch32v30x_flash.h"
#include "ch32v30x_pwr.h"
#include "ch32v30x_rcc.h"
#include "ch32v30x_tim.h"
#include "mini_time.h"
#include "status.h"

#define SAFETY_NMI_MAGIC 0xDEADU

/* 仅在定时器时钟已开启时关闭 MOE 与计数使能 */
static void safety_stop_tim_if_clocked(TIM_TypeDef *tim, uint32_t rcc_reg, uint32_t rcc_mask,
				       bool has_bdtr)
{
	/* 未开时钟的外设寄存器不可直接访问, 先查 RCC 使能位 */
	if ((rcc_reg & rcc_mask) == 0U)
		return;

	if (has_bdtr)
		TIM_CtrlPWMOutputs(tim, DISABLE);
	TIM_Cmd(tim, DISABLE);
}

/**
 * @brief 强制停止全芯片所有 PWM 输出
 * @note  平台内部约定:
 *        - 应做: 由板级安全停机在 hal_cpu_emergency_stop_all_cores() 之前调用; 立即关闭所有定时器主输出 (MOE/刹车/强制低阻态)。
 *        - 不应做: 不得仅停止计数而保留通道电平维持高有效; 不得释放/反初始化 GPIO 导致引脚悬空, 也不得等待周期结束。
 */
mt_err_t hal_pwm_force_stop_all(void)
{
	uint32_t apb2 = RCC->APB2PCENR;
	uint32_t apb1 = RCC->APB1PCENR;

	/* 高级定时器: 先关 MOE 切断互补输出, 再停计数 */
	safety_stop_tim_if_clocked(TIM1, apb2, RCC_APB2Periph_TIM1, true);
	safety_stop_tim_if_clocked(TIM8, apb2, RCC_APB2Periph_TIM8, true);
	safety_stop_tim_if_clocked(TIM9, apb2, RCC_APB2Periph_TIM9, true);
	safety_stop_tim_if_clocked(TIM10, apb2, RCC_APB2Periph_TIM10, true);

	/* 通用/基础定时器 */
	safety_stop_tim_if_clocked(TIM2, apb1, RCC_APB1Periph_TIM2, false);
	safety_stop_tim_if_clocked(TIM3, apb1, RCC_APB1Periph_TIM3, false);
	safety_stop_tim_if_clocked(TIM4, apb1, RCC_APB1Periph_TIM4, false);
	safety_stop_tim_if_clocked(TIM5, apb1, RCC_APB1Periph_TIM5, false);
	safety_stop_tim_if_clocked(TIM6, apb1, RCC_APB1Periph_TIM6, false);
	safety_stop_tim_if_clocked(TIM7, apb1, RCC_APB1Periph_TIM7, false);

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

	/* 关闭 DAC 输出 */
	if ((RCC->APB1PCENR & RCC_APB1Periph_DAC) != 0U)
	{
		DAC_Cmd(DAC_Channel_1, DISABLE);
		DAC_Cmd(DAC_Channel_2, DISABLE);
	}

	/* 暂停所有活跃 DMA 通道, 阻断外设持续搬运 */
	if ((RCC->AHBPCENR & RCC_AHBPeriph_DMA1) != 0U)
	{
		DMA_Cmd(DMA1_Channel1, DISABLE);
		DMA_Cmd(DMA1_Channel2, DISABLE);
		DMA_Cmd(DMA1_Channel3, DISABLE);
		DMA_Cmd(DMA1_Channel4, DISABLE);
		DMA_Cmd(DMA1_Channel5, DISABLE);
		DMA_Cmd(DMA1_Channel6, DISABLE);
		DMA_Cmd(DMA1_Channel7, DISABLE);
	}
	if ((RCC->AHBPCENR & RCC_AHBPeriph_DMA2) != 0U)
	{
		DMA_Cmd(DMA2_Channel1, DISABLE);
		DMA_Cmd(DMA2_Channel2, DISABLE);
		DMA_Cmd(DMA2_Channel3, DISABLE);
		DMA_Cmd(DMA2_Channel4, DISABLE);
		DMA_Cmd(DMA2_Channel5, DISABLE);
		DMA_Cmd(DMA2_Channel6, DISABLE);
		DMA_Cmd(DMA2_Channel7, DISABLE);
		DMA_Cmd(DMA2_Channel8, DISABLE);
		DMA_Cmd(DMA2_Channel9, DISABLE);
		DMA_Cmd(DMA2_Channel10, DISABLE);
		DMA_Cmd(DMA2_Channel11, DISABLE);
	}

	/* 锁定片内 Flash 写保护 */
	FLASH_Lock();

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

	/* 掉电 NMI 路径禁用 Flash/日志/锁, 仅把故障魔数与时间戳直写备份域 */
	RCC_APB1PeriphClockCmd(RCC_APB1Periph_PWR | RCC_APB1Periph_BKP, ENABLE);
	PWR_BackupAccessCmd(ENABLE);
	BKP_WriteBackupRegister(BKP_DR1, SAFETY_NMI_MAGIC);
	BKP_WriteBackupRegister(BKP_DR2, (uint16_t)(ts & 0xFFFFU));
	BKP_WriteBackupRegister(BKP_DR3, (uint16_t)((ts >> 16) & 0xFFFFU));
}
