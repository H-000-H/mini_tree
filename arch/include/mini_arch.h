/**
 * @file mini_arch.h
 * @author H-000-H
 * @brief 架构汇编原语抽象层 (由 arch/<arch>/arch_asm.S 或 arch/stub/arch_stub.c 实现)
 * @note  所有实现均放在真汇编 .S 文件中, 避免在 C/头文件里散落内联汇编。
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#ifndef MINI_ARCH_H
#define MINI_ARCH_H

#include "status.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief 保存当前中断状态并关全局可屏蔽中断
 * @return 进入前的中断状态掩码 (供 arch_irq_restore 恢复)
 */
uint32_t arch_irq_save(void);

/**
 * @brief 恢复全局中断状态
 * @param[in] state arch_irq_save() 返回的掩码
 */
void arch_irq_restore(uint32_t state);

/**
 * @brief 单向关闭全局可屏蔽中断
 */
void arch_irq_disable(void);

/**
 * @brief 单向打开全局可屏蔽中断
 */
void arch_irq_enable(void);

/**
 * @brief 读取当前是否处于中断上下文
 * @return 非零 = 在 ISR; 0 = 在任务上下文
 */
int arch_in_isr(void);

/**
 * @brief 等待中断低功耗指令 (WFI)
 */
void arch_wfi(void);

/**
 * @brief 空指令 (NOP)
 */
void arch_nop(void);

/**
 * @brief 数据内存屏障 (DMB)
 */
void arch_dmb(void);

/**
 * @brief 数据同步屏障 (DSB)
 */
void arch_dsb(void);

/**
 * @brief 指令同步屏障 (ISB / RISC-V fence.i)
 */
void arch_isb(void);

/**
 * @brief 初始化系统节拍定时器 (Weak 默认实现, 板级可强覆盖为任意定时器/SysTick/mtime)
 * @param[in] tick_hz 节拍频率 (Hz)
 * @return 成功返回 MINI_OK; 无默认节拍源时返回 MINI_ERR_NOTSUPP
 */
mt_err_t arch_tick_init(uint32_t tick_hz);

/**
 * @brief 关闭系统节拍定时器 (Weak 默认实现)
 * @return 成功返回 MINI_OK
 */
mt_err_t arch_tick_deinit(void);

/**
 * @brief 系统节拍中断业务钩子 (Weak 空桩, 由调度器强覆盖; 板级节拍 ISR 应调用本函数)
 */
void arch_tick_irq_handler(void);

#ifdef __cplusplus
}
#endif

#endif /* MINI_ARCH_H */
