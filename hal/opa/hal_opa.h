/**
 * @file hal_opa.h
 * @author H-000-H
 * @brief OPA (片内可编程运放) HAL 硬件直投层
 * @note  约定: 返回 mt_err_t; 参数非空; 禁止 enum
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#ifndef HAL_OPA_H
#define HAL_OPA_H

#include "compiler_compat.h"
#include "status.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief OPA 硬件配置 (DTS 直投)
 */
struct hal_opa_config {
	uint8_t	 instance;  /**< 运放实例号 (0=OPA1, 1=OPA2, ...) */
	uint8_t	 mode;	    /**< 工作模式 (0=独立, 1=电压跟随, 2=PGA 放大) */
	uint8_t	 pga_gain;  /**< PGA 增益倍数 (1 / 2 / 4 / 8 / 16 等, 按芯片支持) */
	uint8_t	 pos_input; /**< 同相输入通道选择 (芯片定义) */
	uint8_t	 neg_input; /**< 反相输入通道选择 (芯片定义) */
	uint32_t flags;	    /**< 扩展标志 (如输出接内部 ADC / 高速模式) */
};

/**
 * @brief OPA HAL 设备对象
 */
struct hal_opa_dev {
	struct hal_opa_config cfg;     /**< 当前配置快照 */
	bool		      enabled; /**< 使能状态 */
};

mt_err_t MINI_WARN_UNUSED_RESULT hal_opa_init(struct hal_opa_dev	   *pdev,
					      const struct hal_opa_config *cfg);
mt_err_t MINI_WARN_UNUSED_RESULT hal_opa_deinit(struct hal_opa_dev *pdev);
mt_err_t MINI_WARN_UNUSED_RESULT hal_opa_enable(struct hal_opa_dev *pdev, bool enable);
mt_err_t MINI_WARN_UNUSED_RESULT hal_opa_set_gain(struct hal_opa_dev *pdev, uint8_t pga_gain);

#ifdef __cplusplus
}
#endif

#endif /* HAL_OPA_H */
