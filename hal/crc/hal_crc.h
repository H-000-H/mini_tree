/**
 * @file hal_crc.h
 * @author H-000-H
 * @brief CRC HAL 硬件直投层 (HAL-Only, 无状态单次硬件 CRC 计算)
 * @note  硬件 CRC 寄存器通常全片唯一, 平台实现内部须做好互斥保护
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#ifndef HAL_CRC_H
#define HAL_CRC_H

#include "compiler_compat.h"
#include "status.h"
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief 使用硬件 CRC 外设计算标准 CRC-32 (IEEE 802.3, poly 0x04C11DB7)
 * @param[in]  init_val 初始值 (如 0xFFFFFFFFu, 或上一段结果用于分段累加)
 * @param[in]  data     输入数据指针
 * @param[in]  len      输入字节长度
 * @param[out] out      输出 32 位校验值
 * @return MINI_OK 成功; MINI_ERR_INVAL 参数非法; MINI_ERR_NOTSUPP 平台未实现
 */
mt_err_t MINI_WARN_UNUSED_RESULT hal_crc32(uint32_t init_val, const void *data, size_t len,
					   uint32_t *out);

/**
 * @brief 使用硬件 CRC 外设计算 CRC-16 (如 CCITT 0x1021 / Modbus 0x8005, 由平台约定)
 * @param[in]  init_val 初始值
 * @param[in]  data     输入数据指针
 * @param[in]  len      输入字节长度
 * @param[out] out      输出 16 位校验值
 * @return MINI_OK 成功; MINI_ERR_INVAL 参数非法; MINI_ERR_NOTSUPP 平台未实现
 */
mt_err_t MINI_WARN_UNUSED_RESULT hal_crc16(uint16_t init_val, const void *data, size_t len,
					   uint16_t *out);

#ifdef __cplusplus
}
#endif

#endif /* HAL_CRC_H */
