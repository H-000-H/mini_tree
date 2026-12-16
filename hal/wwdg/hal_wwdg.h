/**
 * @file hal_wwdg.h
 * @author H-000-H
 * @brief WWDG HAL — 窗口看门狗 (PCLK1), 两层模型无 bus
 * @note  喂狗必须在窗口内写 T; 启动后 close 不关硬件
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#ifndef HAL_WWDG_H
#define HAL_WWDG_H

#include "compiler_compat.h"
#include "status.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct hal_wwdg_dev;

/** @brief WWDG 早期唤醒中断 (EWI) 回调 (ISR 上下文) */
typedef void (*hal_wwdg_ewi_cb_t)(struct hal_wwdg_dev *pdev, void *user);

/**
 * @brief WWDG 配置
 * @note  counter(T) 必须在 0x40..0x7F; window(W) 可为 0..0x7F (典型 W < T)
 */
struct hal_wwdg_config {
	uint32_t window;       /**< W[6:0] 窗口比较值, 0..0x7F (非 T 的 0x40 下限约束) */
	uint32_t counter;      /**< T[6:0] 初值, 必须 0x40..0x7F (T[6] 为 1) */
	uint32_t prescaler;    /**< WDGTB 0..3 → /1 /2 /4 /8 */
	uint32_t ewi_enable;   /**< 早期唤醒中断 EWI: 0=关, 1=开 */
	int32_t	 irqn;	       /**< WWDG 中断号; -1=无中断 */
	uint32_t irq_priority; /**< 中断优先级 */
};

/**
 * @brief WWDG 设备对象
 */
struct hal_wwdg_dev {
	struct hal_wwdg_config cfg;	 /**< 配置 */
	int		       active;	 /**< 是否已 start */
	hal_wwdg_ewi_cb_t      ewi_cb;	 /**< 早期唤醒回调 (ISR 上下文) */
	void		      *ewi_user; /**< 回调用户数据 */
};

/**
 * @brief 初始化 WWDG 软件对象 (不启动硬件)
 * @param[in] pdev 设备对象
 * @param[in] cfg  配置 (校验 counter/window 范围)
 * @return MINI_OK 或 MINI_ERR_INVAL
 */
mt_err_t hal_wwdg_init(struct hal_wwdg_dev	    *pdev,
		       const struct hal_wwdg_config *cfg) MINI_WARN_UNUSED_RESULT;

/**
 * @brief 使能 APB1 时钟并启动 WWDG (置 WDGA)
 * @param[in] pdev 设备对象
 * @return MINI_OK 或 MINI_ERR_INVAL
 */
mt_err_t hal_wwdg_start(struct hal_wwdg_dev *pdev) MINI_WARN_UNUSED_RESULT;

/**
 * @brief 窗口内喂狗 (重写 CR 的 T 字段)
 * @param[in] pdev 设备对象 (须已 start); 调用方负责窗口时机
 * @return MINI_OK 或 MINI_ERR_NODEV
 */
mt_err_t hal_wwdg_feed(struct hal_wwdg_dev *pdev) MINI_WARN_UNUSED_RESULT;

/**
 * @brief 注册 WWDG EWI 早期唤醒回调
 * @param[in] pdev 设备对象
 * @param[in] cb   回调函数 (ISR 上下文, NULL 表示清除)
 * @param[in] user 回调用户数据
 * @return MINI_OK 或 MINI_ERR_INVAL
 */
MINI_STATIC_INLINE mt_err_t hal_wwdg_set_ewi_callback(struct hal_wwdg_dev *pdev,
						      hal_wwdg_ewi_cb_t cb, void *user)
{
	if (!pdev)
		return MINI_ERR_INVAL;
	pdev->ewi_cb   = cb;
	pdev->ewi_user = user;
	return MINI_OK;
}

/**
 * @brief 供板级 WWDG_IRQHandler 在清完 EWI 标志后调用, 派发已注册回调
 * @param[in] pdev 设备对象
 */
MINI_STATIC_INLINE void hal_wwdg_ewi_notify_isr(struct hal_wwdg_dev *pdev)
{
	if (pdev && pdev->ewi_cb)
		pdev->ewi_cb(pdev, pdev->ewi_user);
}

#ifdef __cplusplus
}
#endif
#endif
