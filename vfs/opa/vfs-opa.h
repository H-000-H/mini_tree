/**
 * @file vfs-opa.h
 * @author H-000-H
 * @brief vfs-opa 头文件
 * @note 片内可编程运放 VFS 层: 利用可选 open/close 语义, probe 后自动就绪
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#ifndef VFS_OPA_H
#define VFS_OPA_H

#include "compiler_compat.h"
#include "hal_opa.h"
#include "status.h"
#include <stdbool.h>
#include <stdint.h>

struct device;

#ifdef __cplusplus
extern "C" {
#endif

#define OPA_CMD_BASE MINI_MAGIC_REGISTER(OPA)
#define OPA_CMD_SET_GAIN (OPA_CMD_BASE + 0x01) /**< arg: uint8_t (PGA 增益倍数) */
#define OPA_CMD_ENABLE (OPA_CMD_BASE + 0x02)   /**< arg: uint8_t (0=关, 非0=开) */
#define OPA_CMD_GET_INFO (OPA_CMD_BASE + 0x03) /**< arg: struct hal_opa_config */
#define OPA_CMD_COUNT 3

mt_err_t vfs_opa_probe(struct device *pdev) MINI_WARN_UNUSED_RESULT;
mt_err_t vfs_opa_remove(struct device *pdev) MINI_WARN_UNUSED_RESULT;

#ifdef __cplusplus
}
#endif

#endif /* VFS_OPA_H */
