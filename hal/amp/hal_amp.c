/**
 * @file hal_amp.c
 * @author H-000-H
 * @brief hal amp 实现 (Weak 默认实现 — 非 ARM Cortex-M 或双核平台提供强实现覆盖)
 * @note  移植时按各函数 Doxygen @note 平台内部约定实现。
 * @copyright SPDX-License-Identifier: Apache-2.0
 
 *
 * +----------------------------------------------------------------------+
 * | HAL-Only: 无 VFS / 无 DTS (由内核与中断子系统直接调用)               |
 * +----------------------------------------------------------------------+
 */

#include "hal_amp.h"

#include "compiler_compat.h"
#include "mini_arch.h"

#if defined(ESP_PLATFORM)
/* ESP-IDF 构建: 本文件编译为空 — hal_* 由板级组件 (如 hal_esp32s3) 提供 strong
 * 实现, 缺失直接链接报错, 杜绝静默 MINI_ERR_NOTSUPP。非 ESP 构建保留 weak */
#else

#define HAL_NVIC_ISER_BASE 0xE000E100UL
#define HAL_NVIC_ICER_BASE 0xE000E180UL
#define HAL_NVIC_IPR_BASE  0xE000E400UL

/* -------------------------------------------------------------------------- */
/* CPU 紧急停止与 AMP                                                         */
/* -------------------------------------------------------------------------- */

/**
 * @brief 跨核紧急停机 (急停路径最后一步)
 * @note  平台内部约定:
 *        - 应做: 单核平台禁用本核全局中断; 双核/AMP 平台在停本核同时挂起或复位对端核心, 阻断其继续驱动输出。
 *        - 不应做: 不得在内部执行普通 GPIO 电平操作 (上层安全停机流程已在调用本函数前完成 GPIO 拉安全电平)。
 *          不得依赖调度器锁、动态内存或阻塞等待 IPC 应答。
 */
MINI_WEAK void hal_cpu_emergency_stop_all_cores(void)
{
}

/**
 * @brief 启动/释放从核 (Core 1)
 * @note  平台内部约定:
 *        - 应做: 由 system_init 在约定阶段调用; AMP 平台下设置从核入口地址 (如 hal_cpu_baremetal_entry) 并释放从核复位/时钟。
 *          单核平台保持空实现即可。
 *        - 不应做: 不得阻塞等待从核握手就绪 (避免从核异常导致主核启动卡死); 不得重复初始化主核外设。
 */
MINI_WEAK void hal_cpu_secondary_startup(void)
{
}

/**
 * @brief 从核裸机主入口
 * @note  平台内部约定:
 *        - 应做: 供从核启动向量或镜像跳转进入, 执行从核本地初始化后进入裸机主循环 (通常不返回)。
 *        - 不应做: 不得篡改主核独占的全局外设或重新初始化主核系统时钟树。
 */
MINI_WEAK void hal_cpu_baremetal_entry(void)
{
}

/**
 * @brief 获取当前运行核心 ID
 * @note  平台内部约定:
 *        - 应做: 无锁、无阻塞读取硬件核号寄存器并返回 (如 0 表示主核, 1 表示从核; 单核固定返回 0)。
 *        - 不应做: 不得使用静态缓存替代硬件读取, 也不得在中断上下文中引发睡眠或锁竞争。
 */
MINI_WEAK mt_err_t hal_cpu_get_id(void)
{
	return 0;
}

/* -------------------------------------------------------------------------- */
/* ISR 上下文检测                                                             */
/* -------------------------------------------------------------------------- */

/**
 * @brief 判断当前是否处于中断上下文
 * @note  平台内部约定:
 *        - 应做: 无锁读取硬件中断状态寄存器 (Cortex-M 读 IPSR; RISC-V 建议板级覆盖读 PFIC/PLIC 活跃状态或 mcause)。
 *        - 不应做: 不得依赖仅在部分 ISR 里手动维护的软件计数 (易漏或竞态)。
 */
MINI_WEAK int hal_is_in_isr(void)
{
	return arch_in_isr();
}

/* -------------------------------------------------------------------------- */
/* 外设中断控制器操作                                                         */
/* -------------------------------------------------------------------------- */

/**
 * @brief 使能指定硬件中断
 * @note  平台内部约定:
 *        - 应做: Cortex-M 默认写 NVIC ISER; RISC-V (PFIC/PLIC) 等其它架构须由板级提供强实现覆盖。
 *        - 不应做: 不得在此擅自修改全局中断开关或更改其它中断线的优先级。
 */
MINI_WEAK void hal_irq_enable(int irq_num)
{
	if (irq_num < 0)
		return;
#if defined(__ARM_ARCH_7M__) || defined(__ARM_ARCH_7EM__) || defined(__ARM_ARCH_6M__) || \
	defined(__ARM_ARCH_8M_BASE__) || defined(__ARM_ARCH_8M_MAIN__)
	uint32_t reg = ((uint32_t)irq_num >> 5) << 2;
	mini_reg_write32(HAL_NVIC_ISER_BASE + reg, MINI_BIT((uint32_t)irq_num & 0x1FU));
#else
	(void)irq_num;
#endif
}

/**
 * @brief 禁用指定硬件中断
 * @note  平台内部约定:
 *        - 应做: Cortex-M 默认写 NVIC ICER; RISC-V (PFIC 须带 fence.i / PLIC) 须由板级提供强实现覆盖。
 *        - 不应做: 不得在未同步流水线的情况下立即释放 ISR 依赖的上下文。
 */
MINI_WEAK void hal_irq_disable(int irq_num)
{
	if (irq_num < 0)
		return;
#if defined(__ARM_ARCH_7M__) || defined(__ARM_ARCH_7EM__) || defined(__ARM_ARCH_6M__) || \
	defined(__ARM_ARCH_8M_BASE__) || defined(__ARM_ARCH_8M_MAIN__)
	uint32_t reg = ((uint32_t)irq_num >> 5) << 2;
	mini_reg_write32(HAL_NVIC_ICER_BASE + reg, MINI_BIT((uint32_t)irq_num & 0x1FU));
#else
	(void)irq_num;
#endif
}

/**
 * @brief 设置指定硬件中断优先级
 * @note  平台内部约定:
 *        - 应做: Cortex-M 默认按 32-bit 读改写 NVIC IPR (兼容 M0/M0+ 字对齐访问); RISC-V 等其它架构须由板级提供强实现覆盖。
 *        - 不应做: 不得在优先级设置中误触发中断使能。
 */
MINI_WEAK void hal_irq_set_priority(int irq_num, int priority)
{
	if (irq_num < 0)
		return;
#if defined(__ARM_ARCH_7M__) || defined(__ARM_ARCH_7EM__) || defined(__ARM_ARCH_6M__) || \
	defined(__ARM_ARCH_8M_BASE__) || defined(__ARM_ARCH_8M_MAIN__)
	uint32_t addr  = HAL_NVIC_IPR_BASE + (((uint32_t)irq_num >> 2) << 2);
	uint32_t shift = ((uint32_t)irq_num & 3U) * 8U;
	uint32_t val   = mini_reg_read32(addr);
	val &= ~(0xFFUL << shift);
	val |= ((uint32_t)priority & 0xFFUL) << shift;
	mini_reg_write32(addr, val);
#else
	(void)irq_num;
	(void)priority;
#endif
}

/**
 * @brief 获取指定硬件中断优先级
 * @note  平台内部约定:
 *        - 应做: 读取对应中断控制器的优先级字段并返回; 未实现架构或负数 irq_num 返回 0。
 *        - 不应做: 不得修改硬件状态。
 */
MINI_WEAK int hal_irq_get_priority(int irq_num)
{
	if (irq_num < 0)
		return 0;
#if defined(__ARM_ARCH_7M__) || defined(__ARM_ARCH_7EM__) || defined(__ARM_ARCH_6M__) || \
	defined(__ARM_ARCH_8M_BASE__) || defined(__ARM_ARCH_8M_MAIN__)
	uint32_t addr  = HAL_NVIC_IPR_BASE + (((uint32_t)irq_num >> 2) << 2);
	uint32_t shift = ((uint32_t)irq_num & 3U) * 8U;
	return (int)((mini_reg_read32(addr) >> shift) & 0xFFUL);
#else
	(void)irq_num;
	return 0;
#endif
}

#endif /* ESP_PLATFORM */
