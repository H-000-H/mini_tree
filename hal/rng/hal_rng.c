/**
 * @file hal_rng.c
 * @author H-000-H
 * @brief RNG HAL 弱桩实现 (供板级 OBJECT 库强符号覆盖)
 * @copyright SPDX-License-Identifier: Apache-2.0
 
 *
 * +----------------------------------------------------------------------+
 * | HAL-Only: 无 VFS / 无 DTS (全局无状态硬件真随机数入口)               |
 * +----------------------------------------------------------------------+
 */

#include "hal_rng.h"

/**
 * @note 平台内部约定:
 *       - 应做: 打开 TRNG 外设时钟与使能硬件随机数发生器, 等首次种子/就绪标志稳定。
 *       - 不应做: 不要在此阻塞过久; 若硬件初始化失败返回 MINI_ERR_IO/TIMEOUT。
 */
MINI_WEAK mt_err_t hal_rng_init(void)
{
	return MINI_ERR_NOTSUPP;
}

/**
 * @note 平台内部约定:
 *       - 应做: 关闭 TRNG 外设并关闭时钟以省电。
 *       - 不应做: 未初始化时调用不得崩溃, 幂等返回 MINI_OK。
 */
MINI_WEAK mt_err_t hal_rng_deinit(void)
{
	return MINI_ERR_NOTSUPP;
}

/**
 * @note 平台内部约定:
 *       - 应做: 按 32 位 DRDY 轮询或 FIFO 读取并按字节写入 buf (处理非 4 字节对齐尾字节),
 *               内部加临界区/锁保证多任务并发安全; 若硬件报错(如时钟/种子错误)复位恢复或报错。
 *       - 不应做: 不要回退到软件伪随机 (软件回退由上层决策); 必须检查 buf != NULL 且 len > 0。
 */
MINI_WEAK mt_err_t hal_rng_read(void *buf, size_t len)
{
	if (!buf || len == 0U)
		return MINI_ERR_INVAL;
	return MINI_ERR_NOTSUPP;
}

/**
 * @note 平台内部约定:
 *       - 应做: 读取单个 32 位硬件随机数 (默认委托 hal_rng_read, 也可直接读 DR 寄存器)。
 *       - 不应做: 不可对 NULL 指针解引用。
 */
MINI_WEAK mt_err_t hal_rng_u32(uint32_t *out)
{
	if (!out)
		return MINI_ERR_INVAL;
	return hal_rng_read(out, sizeof(*out));
}
