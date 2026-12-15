/**
 * @file hal_opa.c
 * @author H-000-H
 * @brief OPA HAL 弱桩实现 (供板级 OBJECT 库强符号覆盖)
 * @copyright SPDX-License-Identifier: Apache-2.0
 
 *
 * +--------------------------------------------------------------------------+
 * | VFS (vfs-opa.c) DTS -> HAL 字段映射                                      |
 * +------+-------------------------------+-----------------------------------+
 * | 级别 | DTS 属性                      | HAL 配置字段                      |
 * +------+-------------------------------+-----------------------------------+
 * | 必选 | instance                      | cfg.instance (0..3 -> OPA1..OPA4) |
 * | 可选 | mode / pga-gain               | cfg.mode / cfg.pga_gain           |
 * | 可选 | pos-input / neg-input / flags | cfg.{pos_input,neg_input,flags}   |
 * +------+-------------------------------+-----------------------------------+
 */

#include "hal_opa.h"

/**
 * @note 平台内部约定:
 *       - 应做: 配置 OPA 对应模拟 GPIO 引脚(Analog)、多路开关(pos_input/neg_input)、
 *               工作模式与初始 PGA 增益, 但保持未使能直到 hal_opa_enable(..., true)。
 *       - 不应做: 不要在此直接启动 OPA 输出 (除非业务明确调用 enable)。
 */
MINI_WEAK mt_err_t hal_opa_init(struct hal_opa_dev *pdev, const struct hal_opa_config *cfg)
{
	if (!pdev || !cfg)
		return MINI_ERR_INVAL;
	pdev->cfg     = *cfg;
	pdev->enabled = false;
	return MINI_ERR_NOTSUPP;
}

/**
 * @note 平台内部约定:
 *       - 应做: 关闭 OPA 硬件输出并复位/释放模拟通道配置。
 *       - 不应做: 未使能时调用不得报错。
 */
MINI_WEAK mt_err_t hal_opa_deinit(struct hal_opa_dev *pdev)
{
	if (!pdev)
		return MINI_ERR_INVAL;
	pdev->enabled = false;
	return MINI_ERR_NOTSUPP;
}

/**
 * @note 平台内部约定:
 *       - 应做: 置位或清除 OPA 使能位 (CR.EN), 同步更新 pdev->enabled。
 *       - 不应做: 不要修改已配置好的输入通道与增益参数。
 */
MINI_WEAK mt_err_t hal_opa_enable(struct hal_opa_dev *pdev, bool enable)
{
	if (!pdev)
		return MINI_ERR_INVAL;
	pdev->enabled = enable;
	return MINI_ERR_NOTSUPP;
}

/**
 * @note 平台内部约定:
 *       - 应做: 校验 pga_gain 是否为芯片支持档位, 更新 PGA 寄存器与 pdev->cfg.pga_gain;
 *               不支持的倍数返回 MINI_ERR_NOTSUPP。
 *       - 不应做: 非法增益不可静默截断或写错位域。
 */
MINI_WEAK mt_err_t hal_opa_set_gain(struct hal_opa_dev *pdev, uint8_t pga_gain)
{
	if (!pdev || pga_gain == 0U)
		return MINI_ERR_INVAL;
	pdev->cfg.pga_gain = pga_gain;
	return MINI_ERR_NOTSUPP;
}
