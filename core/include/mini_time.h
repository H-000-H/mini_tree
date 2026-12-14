/**
 * @file mini_time.h
 * @author H-000-H
 * @brief 毫秒时钟与延时 (各后端实现)
 * @note  mini_delay_ms: OS后端让出调度器, 裸机版忙等不让出
 * @note  mini_delay_us: 全后端均为短忙等, ISR 中可用
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#ifndef MINI_TIME_H
#define MINI_TIME_H

#include "compiler_compat.h"
#include "compiler_inline.h"
#include "mini_arch.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief 执行 WFI 等待中断 (低功耗忙等)
 * @note 仅屏蔽中断等待事件; 裸机延时与裸机互斥锁自旋共用。
 *       未支持的目标退化为空操作。
 */
MINI_STATIC_INLINE void mini_wfi(void)
{
	arch_wfi();
}

/**
 * @brief 获取当前时间 (毫秒, 单调递增)
 * @return 自启动以来的毫秒数
 */
uint32_t mini_time_ms(void);

/**
 * @brief 延时毫秒
 * @param[in] ms 毫秒 (0 立即返回)
 * @note OS 后端会阻塞并让出调度器; 裸机为 WFI 忙等, 期间整个系统停摆
 */
void mini_delay_ms(uint32_t ms);

/**
 * @brief 忙等微秒 (1-Wire / bitbang 等短时序)
 * @param[in] us 微秒 (0 立即返回)
 * @note 不让出调度器; ISR 中可用
 */
void mini_delay_us(uint32_t us);

#ifdef __cplusplus
}
#endif

#endif /* MINI_TIME_H */
