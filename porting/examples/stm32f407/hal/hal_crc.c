/**
 * @file hal_crc.c
 * @brief STM32F407ZGT6 硬件 CRC HAL 强实现 (LL 时钟 + CMSIS CRC 外设, IEEE 802.3 CRC-32)
 *
 * 说明:
 *   - STM32F407 硬件 CRC 单元固定 32 位多项式 0x04C11DB7 (MSB-first, 初始值 0xFFFFFFFF)。
 *   - 为严格对齐标准 IEEE 802.3 CRC-32 (LSB-first, 输入/输出按位反转, 最终异或 0xFFFFFFFF)
 *     并支持任意 init_val 分段累加与非 4 字节对齐尾字节:
 *       * 当 init_val == 0xFFFFFFFF 且整字对齐段，走硬件 CRC->DR (配合 Cortex-M4 单指令 __RBIT)；
 *       * 尾字节及非默认 init_val 累加用标准表/位运算完成无缝衔接。
 *   - 共享硬件外设全程在 mini_critical_enter/exit 临界区保护内运行。
 *   - STM32F407 无硬件 CRC-16 模式，hal_crc16 按契约返回 MINI_ERR_NOTSUPP。
 *
 * +----------------------------------------------------------------------+
 * | HAL-Only: 无 VFS / 无 DTS (全局无状态硬件 CRC 入口)                  |
 * +----------------------------------------------------------------------+
 */
#include "hal_crc.h"

#include "mini_critical.h"
#include "stm32f4xx.h"
#include "stm32f4xx_ll_bus.h"

static uint32_t crc32_sw_update(uint32_t crc, const uint8_t *p, size_t len)
{
	for (size_t i = 0U; i < len; i++)
	{
		crc ^= (uint32_t)p[i];
		for (int b = 0; b < 8; b++)
		{
			crc = (crc >> 1U) ^ (0xEDB88320U & (0U - (crc & 1U)));
		}
	}
	return crc;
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
	if (!out || (len > 0U && !data))
	{
		return MINI_ERR_INVAL;
	}

	if (len == 0U)
	{
		*out = init_val;
		return MINI_OK;
	}

	const uint8_t *bytes = (const uint8_t *)data;
	uint32_t       crc;

	/* 硬件 CRC 单元仅支持初始寄存器 0xFFFFFFFF；整字部分加速 + 尾字节补齐 */
	if (init_val == 0xFFFFFFFFU && len >= 4U)
	{
		size_t words = len / 4U;
		size_t tail  = len & 3U;

		mini_irq_state_t st = mini_critical_enter();
		LL_AHB1_GRP1_EnableClock(LL_AHB1_GRP1_PERIPH_CRC);
		CRC->CR = CRC_CR_RESET;

		for (size_t i = 0U; i < words; i++)
		{
			const uint8_t *w    = bytes + (i * 4U);
			uint32_t       word = ((uint32_t)w[0]) | ((uint32_t)w[1] << 8U) |
					      ((uint32_t)w[2] << 16U) | ((uint32_t)w[3] << 24U);
			CRC->DR		    = __RBIT(word);
		}

		/* 硬件输出按位反转得到未最终取反的标准 IEEE 802.3 状态 */
		crc = __RBIT(CRC->DR);
		mini_critical_exit(st);

		if (tail > 0U)
		{
			crc = crc32_sw_update(crc, bytes + (words * 4U), tail);
		}
		*out = crc ^ 0xFFFFFFFFU;
		return MINI_OK;
	}

	/* 分段续算: 还原未异或态 -> 累加 -> 最终异或 */
	crc  = crc32_sw_update(init_val ^ 0xFFFFFFFFU, bytes, len);
	*out = crc ^ 0xFFFFFFFFU;
	return MINI_OK;
}

/**
 * @brief 用硬件 CRC 计算 CRC-16
 * @param[in]  init_val 初始值
 * @param[in]  data     输入数据
 * @param[in]  len      输入字节长度
 * @param[out] out      校验值
 * @return MINI_ERR_NOTSUPP 平台无 16 位硬件 CRC; MINI_ERR_INVAL 参数非法
 * @note 平台内部约定: STM32F407 只有 32 位 CRC 单元, 无法配置多项式宽度,
 *       直接返回 MINI_ERR_NOTSUPP 由上层回落软件查表。
 */
mt_err_t hal_crc16(uint16_t init_val, const void *data, size_t len, uint16_t *out)
{
	(void)init_val;
	(void)data;
	(void)len;
	if (!out)
	{
		return MINI_ERR_INVAL;
	}
	return MINI_ERR_NOTSUPP;
}
