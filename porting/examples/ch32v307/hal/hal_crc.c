/**
 * @file hal_crc.c
 * @brief CH32V307 硬件 CRC HAL (基于 WCH SPL ch32v30x_crc, 对齐 IEEE 802.3 / zlib.crc32)
 * @note  CH32V307 移植要点:
 *        - 硬件仅 32 位多项式 0x04C11DB7 且无初值寄存器: init=0xFFFFFFFF 走硬件, 分段续算走软件反射
 *        - 末字不足 4 字节逆推去零; 硬件寄存器全片共享, 计算期临界区保护; CRC-16 返回 NOTSUPP
 *
 * +----------------------------------------------------------------------+
 * | HAL-Only: 无 VFS / 无 DTS (全局无状态硬件 CRC 入口)                  |
 * +----------------------------------------------------------------------+
 */

#include "hal_crc.h"

#include "ch32v30x_crc.h"
#include "ch32v30x_rcc.h"
#include "compiler_compat.h"
#include "mini_critical.h"
#include "status.h"

#if defined(ESP_PLATFORM)
/* ESP-IDF 构建: 本文件编译为空 — hal_* 由板级组件 (如 hal_esp32s3) 提供 strong
 * 实现, 缺失直接链接报错, 杜绝静默 MINI_ERR_NOTSUPP。非 ESP 构建保留 weak stub 兜底。 */
#else

/* CH32 CRC 单元: 多项式 0x04C11DB7, MSB-first, 无输入/输出反射, 只接受 32 位字,
 * 且没有 CRC_INIT 寄存器 (复位值固定 0xFFFFFFFF)。反射式 IEEE 802.3 与它的关系是
 * 每字节位倒序、状态 32 位倒序、结果取反, 所以硬件路径先按该换算喂字。 */
#define CRC32_POLY 0x04C11DB7U
#define CRC32_POLY_REFLECTED 0xEDB88320U
#define CRC32_HW_SEED 0xFFFFFFFFU

/* 单字节位倒序 (用于反射域与硬件 MSB-first 换算) */
static uint8_t crc_bitrev8(uint8_t v)
{
	v = (uint8_t)(((v & 0xF0U) >> 4) | ((v & 0x0FU) << 4));
	v = (uint8_t)(((v & 0xCCU) >> 2) | ((v & 0x33U) << 2));
	v = (uint8_t)(((v & 0xAAU) >> 1) | ((v & 0x55U) << 1));
	return v;
}

/* 32 位字位倒序 */
static uint32_t crc_bitrev32(uint32_t v)
{
	return ((uint32_t)crc_bitrev8((uint8_t)(v)) << 24) |
	       ((uint32_t)crc_bitrev8((uint8_t)(v >> 8)) << 16) |
	       ((uint32_t)crc_bitrev8((uint8_t)(v >> 16)) << 8) |
	       (uint32_t)crc_bitrev8((uint8_t)(v >> 24));
}

/* 反射域软件续算: 供非 0xFFFFFFFF 初值 (分段累加) 使用 */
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

/* 逆推 bits 个"输入 0"的 MSB-first 步进 (CRC 步进可逆) */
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

/* 硬件路径: 固定从复位值 0xFFFFFFFF 起步, 返回反射域状态 */
static uint32_t crc32_hw_reflect(const uint8_t *p, size_t len)
{
	mini_irq_state_t irq;
	uint32_t	 state;
	size_t		 tail;

	irq = mini_critical_enter();

	RCC_AHBPeriphClockCmd(RCC_AHBPeriph_CRC, ENABLE);
	CRC_ResetDR(); /* DR = 0xFFFFFFFF, 与反射域初值一致 */

	/* 每个字: 4 字节保持原序, 每字节位倒序后高字节先处理 */
	for (size_t off = 0U; off < len; off += 4U)
	{
		uint32_t word = 0U;
		size_t	 n    = ((len - off) >= 4U) ? 4U : (len - off);

		for (size_t k = 0U; k < n; k++)
			word |= (uint32_t)crc_bitrev8(p[off + k]) << ((3U - k) * 8U);
		(void)CRC_CalcCRC(word);
	}

	state = CRC_GetCRC();

	/* 末字不足 4 字节时补的零被硬件当作消息比特算进去了, 逆推回来 */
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
MINI_WEAK mt_err_t hal_crc32(uint32_t init_val, const void *data, size_t len, uint32_t *out)
{
	const uint8_t *p = (const uint8_t *)data;
	uint32_t       state;

	if (!p || !out || len == 0U)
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
 * @note 平台内部约定: CH32V307 只有 32 位 CRC 单元, 无法配置多项式宽度,
 *       直接返回 MINI_ERR_NOTSUPP 由上层回落软件查表。
 */
MINI_WEAK mt_err_t hal_crc16(uint16_t init_val, const void *data, size_t len, uint16_t *out)
{
	MINI_UNUSED_PARAM(init_val);
	if (!data || !out || len == 0U)
		return MINI_ERR_INVAL;
	return MINI_ERR_NOTSUPP;
}

#endif /* ESP_PLATFORM */
