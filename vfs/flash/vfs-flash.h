/**
 * @file vfs-flash.h
 * @author H-000-H
 * @brief vfs-flash 头文件
 * @note 片内 Flash VFS 层: file_operations + dev_lifecycle + DTS 分区参数
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#ifndef VFS_FLASH_H
#define VFS_FLASH_H

#include "compiler_compat.h"
#include "hal_flash.h"
#include "status.h"
#include <stddef.h>
#include <stdint.h>

struct device;

#ifdef __cplusplus
extern "C" {
#endif

#define FLASH_CMD_BASE MINI_MAGIC_REGISTER(FLASH)
#define FLASH_CMD_READ (FLASH_CMD_BASE + 0x01)	   /**< arg: struct vfs_flash_rw_arg */
#define FLASH_CMD_WRITE (FLASH_CMD_BASE + 0x02)	   /**< arg: struct vfs_flash_rw_arg */
#define FLASH_CMD_ERASE (FLASH_CMD_BASE + 0x03)	   /**< arg: struct vfs_flash_erase_arg */
#define FLASH_CMD_GET_INFO (FLASH_CMD_BASE + 0x04) /**< arg: struct hal_flash_config */
#define FLASH_CMD_SEEK (FLASH_CMD_BASE + 0x05)	   /**< arg: uint32_t (设置顺序读写游标) */
#define FLASH_CMD_COUNT 5

/** FLASH_CMD_READ / FLASH_CMD_WRITE 参数 */
struct vfs_flash_rw_arg {
	uint32_t offset; /**< 相对分区基址的字节偏移 */
	void	*buf;	 /**< 数据缓冲区 */
	size_t	 len;	 /**< 字节长度 */
};

/** FLASH_CMD_ERASE 参数 */
struct vfs_flash_erase_arg {
	uint32_t offset; /**< 相对分区基址的字节偏移 (按 erase_size 对齐) */
	size_t	 len;	 /**< 擦除字节长度 (按 erase_size 对齐) */
};

mt_err_t vfs_flash_probe(struct device *pdev) MINI_WARN_UNUSED_RESULT;
mt_err_t vfs_flash_remove(struct device *pdev) MINI_WARN_UNUSED_RESULT;

#ifdef __cplusplus
}
#endif

#endif /* VFS_FLASH_H */
