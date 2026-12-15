/**
 * @file hal_platform_safety.c
 * @author H-000-H
 * @brief hal platform safety 实现
 * @note  移植时按各函数 Doxygen @note 平台内部约定实现。
 * @copyright SPDX-License-Identifier: Apache-2.0
 
 *
 * +----------------------------------------------------------------------+
 * | HAL-Only: 无 VFS / 无 DTS (由安全停机与 BOD NMI 路径直接调用)        |
 * +----------------------------------------------------------------------+
 */

#include "hal_platform_safety.h"

#include "compiler_compat.h"
#include "status.h"
#if defined(ESP_PLATFORM)
/* ESP-IDF 构建: 本文件编译为空 — hal_* 由板级组件 (如 hal_esp32s3) 提供 strong
 * 实现, 缺失直接链接报错, 杜绝静默 MINI_ERR_NOTSUPP。非 ESP 构建保留 weak stub 兜底。 */
#else
/**
 * @brief 锁死关键硬件外设 (安全停机路径)
 * @note  平台内部约定:
 *        - 应做: 由 safe_state 在置位进入标志与用户安全钩子之后调用; 直接在寄存器层面切断/锁定高危外设输出
 *          (如关闭使能、开启刹车/写保护锁)。
 *        - 不应做: 不得调用动态内存、日志阻塞输出、延时轮询或依赖调度器/中断驱动的原语 (此时系统可能已处于故障态)。
 */
MINI_WEAK mt_err_t hal_platform_critical_hardware_lock(void)
{
	return MINI_OK;
}

/**
 * @brief 强制停止全芯片所有 PWM 输出
 * @note  平台内部约定:
 *        - 应做: 由板级安全停机在 hal_cpu_emergency_stop_all_cores() 之前调用; 立即关闭所有定时器主输出 (MOE/刹车/强制低阻态)。
 *        - 不应做: 不得仅停止计数而保留通道电平维持高有效; 不得释放/反初始化 GPIO 导致引脚悬空, 也不得等待周期结束。
 */
MINI_WEAK mt_err_t hal_pwm_force_stop_all(void)
{
	return MINI_OK;
}

/**
 * @brief NMI/故障紧急标记
 * @note  平台内部约定:
 *        - 应做: 在 safe_state 流程末段原子/直写记录故障时间戳或状态标记到保留寄存器/备份域 (BKP/RTC)。
 *        - 不应做: 不得执行耗时擦写 Flash、打印阻塞串口日志、或任何可能再次触发异常的操作。
 */
MINI_WEAK void hal_platform_nmi_emergency_stamp(void)
{
}
#endif /* ESP_PLATFORM */
