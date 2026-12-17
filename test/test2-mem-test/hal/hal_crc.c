/**
 * @file hal_crc.c
 * @brief STM32F103C8T6 硬件 CRC HAL (纯 LL 实现: stm32f1xx_ll_crc.h, 对齐 IEEE 802.3)
 * @note  STM32F1 CRC 固定 32 位多项式 0x04C11DB7、MSB-first、复位值 0xFFFFFFFF 且无初值寄存器:
 *        - init_val == 0xFFFFFFFF 走硬件 CRC 引擎 (临界区保护共享寄存器)
 *        - 非 0xFFFFFFFF 分段续算走软件反射算法，确保与 IEEE 802.3 / zlib.crc32 完全一致
 *        - F1 无 16 位硬件 CRC, hal_crc16 返回 MINI_ERR_NOTSUPP 供上层回落软件查表
 *
 * +----------------------------------------------------------------------+
 * | HAL-Only: 无 VFS / 无 DTS (全局无状态硬件 CRC 入口)                  |
 * +----------------------------------------------------------------------+
 */

#include "hal_crc.h"

#include "compiler_compat.h"
#include "mini_critical.h"
#include "status.h"
#include "stm32f1xx.h"
#include "stm32f1xx_ll_bus.h"
#include "stm32f1xx_ll_crc.h"

#define CRC32_POLY 0x04C11DB7U
#define CRC32_POLY_REFLECTED 0xEDB88320U
#define CRC32_HW_SEED 0xFFFFFFFFU

static uint8_t crc_bitrev8(uint8_t v)
{
	v = (uint8_t)(((v & 0xF0U) >> 4) | ((v & 0x0FU) << 4));
	v = (uint8_t)(((v & 0xCCU) >> 2) | ((v & 0x33U) << 2));
	v = (uint8_t)(((v & 0xAAU) >> 1) | ((v & 0x55U) << 1));
	return v;
}

static uint32_t crc_bitrev32(uint32_t v)
{
	return ((uint32_t)crc_bitrev8((uint8_t)(v)) << 24) |
	       ((uint32_t)crc_bitrev8((uint8_t)(v >> 8)) << 16) |
	       ((uint32_t)crc_bitrev8((uint8_t)(v >> 16)) << 8) |
	       (uint32_t)crc_bitrev8((uint8_t)(v >> 24));
}

static uint32_t crc32_sw_reflect(uint32_t state, const uint8_t *p, size_t len)
{
	for (size_t i = 0U; i < len; i++)
	{
		state ^= p[i];
		for (uint32_t bit = 0U; bit < 8U; bit++)
			state = (state >> 1) ^ (((state & 1U) != 0U) ? CRC32_POLY_REFLECTED : 0U);
	}
	return state;
}

static uint32_t crc32_hw_unshift(uint32_t state, uint32_t bits)
{
	for (uint32_t i = 0U; i < bits; i++)
	{
		uint32_t lsb = state & 1U;

		state ^= (lsb != 0U) ? CRC32_POLY : 0U;
		state = (state >> 1) | (lsb << 31);
	}
	return state;
}

static uint32_t crc32_hw_reflect(const uint8_t *p, size_t len)
{
	mini_irq_state_t irq;
	uint32_t	 state;
	size_t		 tail;

	irq = mini_critical_enter();

	LL_AHB1_GRP1_EnableClock(LL_AHB1_GRP1_PERIPH_CRC);
	LL_CRC_ResetCRCCalculationUnit(CRC);

	for (size_t off = 0U; off < len; off += 4U)
	{
		uint32_t word = 0U;
		size_t	 n    = ((len - off) >= 4U) ? 4U : (len - off);

		for (size_t k = 0U; k < n; k++)
			word |= (uint32_t)crc_bitrev8(p[off + k]) << ((3U - k) * 8U);
		LL_CRC_FeedData32(CRC, word);
	}

	state = LL_CRC_ReadData32(CRC);

	tail = len % 4U;
	if (tail != 0U)
		state = crc32_hw_unshift(state, 8U * (4U - tail));

	mini_critical_exit(irq);
	return crc_bitrev32(state);
}

/**
 * @brief 用硬件 CRC 计算 CRC-32 (IEEE 802.3, 与 zlib.crc32 一致)
 * @param[in]  init_val 初始值: 新计算传 0xFFFFFFFF, 分段续算传 ~上一次返回值
 * @param[in]  data     输入数据
 * @param[in]  len      输入字节长度
 * @param[out] out      校验值
 * @return MINI_OK 成功; MINI_ERR_INVAL 参数非法
 * @note 平台内部约定:
 *       - 硬件无初值寄存器, 只有 init_val==0xFFFFFFFF 时走硬件, 其余分段续算走
 *         软件反射算法 (结果一致);
 *       - 硬件寄存器全片共用, 计算期间用临界区保护;
 *       - 分段累加不能直接传上一次返回值, 需取反: init = ~上一次 out。
 */
mt_err_t hal_crc32(uint32_t init_val, const void *data, size_t len, uint32_t *out)
{
	const uint8_t *p = (const uint8_t *)data;
	uint32_t       state;

	if (!p || !out || (len == 0U))
		return MINI_ERR_INVAL;

	if (init_val == CRC32_HW_SEED)
		state = crc32_hw_reflect(p, len);
	else
		state = crc32_sw_reflect(init_val, p, len);

	*out = ~state;
	return MINI_OK;
}

/**
 * @brief 用硬件 CRC 计算 CRC-16
 * @param[in]  init_val 初始值
 * @param[in]  data     输入数据
 * @param[in]  len      输入字节长度
 * @param[out] out      校验值
 * @return MINI_ERR_NOTSUPP 平台无 16 位硬件 CRC; MINI_ERR_INVAL 参数非法
 * @note 平台内部约定: STM32F103 只有 32 位 CRC 单元, 无法配置多项式宽度,
 *       直接返回 MINI_ERR_NOTSUPP 由上层回落软件查表。
 */
mt_err_t hal_crc16(uint16_t init_val, const void *data, size_t len, uint16_t *out)
{
	MINI_UNUSED_PARAM(init_val);
	if (!data || !out || (len == 0U))
		return MINI_ERR_INVAL;
	return MINI_ERR_NOTSUPP;
}
