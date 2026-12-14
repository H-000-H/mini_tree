/**
 * @file it_template.c
 * @brief 板级中断与异常入口模板 — 复制到 <proj>/User/ (或整合进芯片的 *_it.c)
 * @note  本文件是中断胶水层:
 *        - ARM Cortex-M: 普通函数签名即可直接进向量表
 *        - RISC-V (如 CH32V307): 入口函数必须加 __attribute__((interrupt("WCH-Interrupt-fast")))
 *          或 __attribute__((interrupt("machine")))
 */

#include "mini_arch.h"
#include "safe_state.h"

#if defined(__riscv)
#define BOARD_ISR_ATTR __attribute__((interrupt("machine")))
#else
#define BOARD_ISR_ATTR
#endif

/**
 * @brief 系统节拍中断入口 (若使用 Cortex-M 默认 SysTick 或板级强覆盖的 arch_tick_init)
 * @note  若板级强覆盖了 SysTick_Handler (如调 HAL_IncTick), 必须链式调用 arch_tick_irq_handler()
 */
BOARD_ISR_ATTR void SysTick_Handler(void)
{
	arch_tick_irq_handler();
}

/**
 * @brief NMI 不可屏蔽中断: 记录紧急故障标记
 */
BOARD_ISR_ATTR void NMI_Handler(void)
{
	safe_state_nmi_emergency_stamp();
	while (1) {
		arch_nop();
	}
}

/**
 * @brief 硬件异常: 进入安全停机状态 (冻结调度器 + 关中断 + 锁死高危输出)
 */
BOARD_ISR_ATTR void HardFault_Handler(void)
{
	enter_safe_state();
}

/*
 * 若使用 DTS chosen { scheduler-tim = &timN; } 作为调度器节拍源,
 * 在对应定时器中断入口中清硬件更新标志并调用 arch_tick_irq_handler() (或 xscheduler_tim_irq_handler()):
 *
 * BOARD_ISR_ATTR void TIMx_IRQHandler(void)
 * {
 *     // 1. 清外设 TIM 更新中断标志位
 *     // 2. 通知调度器:
 *     xscheduler_tim_irq_handler();
 * }
 */
