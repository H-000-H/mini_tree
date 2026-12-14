/**
 * @file hal_rng.h
 * @author H-000-H
 * @brief RNG HAL 硬件直投层 (HAL-Only, 平台无关硬件真随机数接口)
 * @note  全局无状态真随机数入口; 不走 VFS
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#ifndef HAL_RNG_H
#define HAL_RNG_H

#include "compiler_compat.h"
#include "status.h"
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief 初始化硬件 RNG 外设 (开时钟与 TRNG 使能)
 * @return MINI_OK 成功; MINI_ERR_NOTSUPP 平台未实现
 */
mt_err_t MINI_WARN_UNUSED_RESULT hal_rng_init(void);

/**
 * @brief 反初始化硬件 RNG 外设 (关 TRNG 与时钟)
 * @return MINI_OK 成功; MINI_ERR_NOTSUPP 平台未实现
 */
mt_err_t MINI_WARN_UNUSED_RESULT hal_rng_deinit(void);

/**
 * @brief 读取指定字节数的硬件真随机数
 * @param[out] buf 输出缓冲区 (非空)
 * @param[in]  len 读取字节数 (> 0)
 * @return MINI_OK 成功; MINI_ERR_INVAL 参数非法; MINI_ERR_TIMEOUT 硬件未就绪;
 *         MINI_ERR_NOTSUPP 平台未实现
 */
mt_err_t MINI_WARN_UNUSED_RESULT hal_rng_read(void *buf, size_t len);

/**
 * @brief 读取一个 32 位硬件真随机数
 * @param[out] out 输出 32 位随机数指针 (非空)
 * @return MINI_OK 成功; 其他负数错误码
 */
mt_err_t MINI_WARN_UNUSED_RESULT hal_rng_u32(uint32_t *out);

#ifdef __cplusplus
}
#endif

#endif /* HAL_RNG_H */
