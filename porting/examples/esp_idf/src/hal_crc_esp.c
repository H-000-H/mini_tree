/**
 * @file hal_crc_esp.c
 * @brief ESP 全系列 CRC HAL (基于 ESP-IDF ROM 库 esp_rom_crc.h 官方函数)
 * @note  ESP 全系列 移植要点:
 *        - hal_crc32(): 委托 ROM esp_rom_crc32_le(~init_val, data, len), 与 IEEE 802.3 / zlib.crc32 完全一致
 *        - hal_crc16(): 委托 ROM esp_rom_crc16_le((uint16_t)~init_val, data, len) 实现 CRC-16/CCITT
 *        - ROM 查表纯无状态函数, 天然线程/中断安全, 无需锁或寄存器操作
 *
 * +----------------------------------------------------------------------+
 * | HAL-Only: 无 VFS / 无 DTS (全局无状态硬件 CRC 入口)                  |
 * +----------------------------------------------------------------------+
 */

#include "hal_crc.h"

#include "compiler_compat.h"
#include "esp_rom_crc.h"
#include "status.h"

mt_err_t hal_crc32(uint32_t init_val, const void *data, size_t len, uint32_t *out)
{
	if ((out == NULL) || ((data == NULL) && (len > 0U)))
		return MINI_ERR_INVAL;

	if (len == 0U)
	{
		*out = ~init_val;
		return MINI_OK;
	}

	/* esp_rom_crc32_le 内部首尾各做一次 ~:
	 *   新计算传 init_val=0xFFFFFFFF -> ~init_val=0 -> 输出标准 IEEE 802.3 CRC-32;
	 *   分段续算传 ~上次返回值 -> ~init_val=上次返回值 -> 无缝续算。 */
	*out = esp_rom_crc32_le(~init_val, (const uint8_t *)data, (uint32_t)len);
	return MINI_OK;
}

mt_err_t hal_crc16(uint16_t init_val, const void *data, size_t len, uint16_t *out)
{
	if ((out == NULL) || ((data == NULL) && (len > 0U)))
		return MINI_ERR_INVAL;

	if (len == 0U)
	{
		*out = init_val;
		return MINI_OK;
	}

	*out = (uint16_t)(~esp_rom_crc16_le((uint16_t)~init_val, (const uint8_t *)data,
					    (uint32_t)len));
	return MINI_OK;
}
