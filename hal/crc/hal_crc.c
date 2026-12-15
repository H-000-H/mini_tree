/**
 * @file hal_crc.c
 * @author H-000-H
 * @brief CRC HAL 弱桩实现 (供板级 OBJECT 库强符号覆盖)
 * @copyright SPDX-License-Identifier: Apache-2.0
 
 *
 * +----------------------------------------------------------------------+
 * | HAL-Only: 无 VFS / 无 DTS (全局无状态硬件 CRC 入口)                  |
 * +----------------------------------------------------------------------+
 */

#include "hal_crc.h"

/**
 * @note 平台内部约定:
 *       - 应做: 内部加锁或临界区保护共享 CRC 硬件寄存器; 装载 init_val、按字节/字写入 data
 *               (注意处理末尾不足 4 字节的数据与输入输出反转/异或语义, 对齐 IEEE 802.3)。
 *       - 不应做: 不要把未保护的全局状态留在硬件寄存器里让并发任务互相污染。
 */
MINI_WEAK mt_err_t hal_crc32(uint32_t init_val, const void *data, size_t len, uint32_t *out)
{
	MINI_UNUSED_PARAM(init_val);
	if (!data || !out || len == 0U)
		return MINI_ERR_INVAL;
	return MINI_ERR_NOTSUPP;
}

/**
 * @note 平台内部约定:
 *       - 应做: 若硬件支持可配置多项式/16 位 CRC 则互斥计算并返回; 不支持 16 位硬件模式时
 *               直接返回 MINI_ERR_NOTSUPP 由上层回落软件查表。
 *       - 不应做: 不可强行用 32 位多项式冒充 16 位 CRC 返回错误结果。
 */
MINI_WEAK mt_err_t hal_crc16(uint16_t init_val, const void *data, size_t len, uint16_t *out)
{
	MINI_UNUSED_PARAM(init_val);
	if (!data || !out || len == 0U)
		return MINI_ERR_INVAL;
	return MINI_ERR_NOTSUPP;
}
