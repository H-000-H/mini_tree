/**
 * @file hal_flash.h
 * @author H-000-H
 * @brief Flash HAL 硬件直投层 (片内 Flash 分区读写擦除, 平台无关接口)
 * @note  约定: 返回 mt_err_t; 参数必须非空指针; 禁止 enum
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#ifndef HAL_FLASH_H
#define HAL_FLASH_H

#include "compiler_compat.h"
#include "status.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Flash 分区/控制器配置 (DTSI 直投)
 */
struct hal_flash_config {
	uintptr_t base_addr;   /**< 分区物理基址 */
	uint32_t  size;	       /**< 分区总大小 (字节) */
	uint32_t  erase_size;  /**< 最小擦除粒度 (字节, 如 4096) */
	uint32_t  write_align; /**< 最小写入对齐粒度 (字节, 如 2 / 4 / 8 / 32) */
	uint32_t  flags;       /**< 平台扩展标志 (如 Bank / 快速模式) */
};

/**
 * @brief Flash HAL 设备对象
 */
struct hal_flash_dev {
	struct hal_flash_config cfg;	 /**< 配置快照 */
	bool			is_open; /**< 运行时打开状态 */
};

/**
 * @brief 初始化 Flash 对象 (仅校验与缓存几何参数, 不操作硬件擦写)
 */
mt_err_t MINI_WARN_UNUSED_RESULT hal_flash_init(struct hal_flash_dev	     *pdev,
						const struct hal_flash_config *cfg);

/**
 * @brief 反初始化 Flash 对象
 */
mt_err_t MINI_WARN_UNUSED_RESULT hal_flash_deinit(struct hal_flash_dev *pdev);

/**
 * @brief 打开 Flash 分区
 */
mt_err_t MINI_WARN_UNUSED_RESULT hal_flash_open(struct hal_flash_dev *pdev);

/**
 * @brief 关闭 Flash 分区
 */
mt_err_t MINI_WARN_UNUSED_RESULT hal_flash_close(struct hal_flash_dev *pdev);

/**
 * @brief 读取 Flash 数据 (相对 base_addr 的字节偏移)
 */
mt_err_t MINI_WARN_UNUSED_RESULT hal_flash_read(struct hal_flash_dev *pdev, uint32_t offset,
						void *buf, size_t len);

/**
 * @brief 写入 Flash 数据 (调用前目标区域须已擦除, 且 offset/len 满足 write_align 对齐)
 */
mt_err_t MINI_WARN_UNUSED_RESULT hal_flash_write(struct hal_flash_dev *pdev, uint32_t offset,
						 const void *buf, size_t len);

/**
 * @brief 擦除 Flash 区域 (offset 与 len 须按 erase_size 对齐)
 */
mt_err_t MINI_WARN_UNUSED_RESULT hal_flash_erase(struct hal_flash_dev *pdev, uint32_t offset,
						 size_t len);

/**
 * @brief 获取 Flash 分区几何信息
 */
mt_err_t MINI_WARN_UNUSED_RESULT hal_flash_get_info(const struct hal_flash_dev *pdev,
						    struct hal_flash_config    *info);

#ifdef __cplusplus
}
#endif

#endif /* HAL_FLASH_H */
