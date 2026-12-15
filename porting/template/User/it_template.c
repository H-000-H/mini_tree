/**
 * @file it_template.c
 * @brief 板级异常入口模板 — 复制到 <proj>/User/ (或整合进芯片的 *_it.c)
 * @note  本文件只放板级必须自己提供的异常入口:
 *        - ARM Cortex-M: 普通函数签名即可直接进向量表
 *        - RISC-V (如 CH32V307): 入口函数必须加 __attribute__((interrupt("WCH-Interrupt-fast")))
 *          或 __attribute__((interrupt("machine")))
 * @note  不要在这里定义 SysTick_Handler: 裸机由 arch/arm/cortex-m/arch_tick.c 的弱实现提供,
 *        RT-Thread 由 mini_backend_rtthread.c 的强实现提供 (同为强符号会重复定义链接失败)。
 *        只有改用自定义节拍源时才覆盖它, 并链式调用 arch_tick_irq_handler()。
 */

#include "mini_arch.h"
#include "safe_state.h"

#if defined(__riscv)
#define BOARD_ISR_ATTR __attribute__((interrupt("machine")))
#else
#define BOARD_ISR_ATTR
#endif

/**
 * @brief NMI 不可屏蔽中断: 记录紧急故障标记后原地停机
 * @note  NMI 不能走 enter_safe_state() (它要求 Task 上下文), 只能用 nmi_emergency_stamp。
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
 * @note  enter_safe_state() 永不返回, 且必须带 reason 字符串 (透传给用户钩子)。
 */
BOARD_ISR_ATTR void HardFault_Handler(void)
{
	enter_safe_state("HardFault");
}

/*
 * 使用 DTS chosen { scheduler-tim = &timN; } 作为调度器节拍源时,
 * 在对应定时器中断入口中清硬件更新标志并调用 xscheduler_tim_irq_handler():
 *
 * BOARD_ISR_ATTR void TIMx_IRQHandler(void)
 * {
 *     // 1. 清外设 TIM 更新中断标志位
 *     // 2. 通知调度器:
 *     xscheduler_tim_irq_handler();
 * }
 */
