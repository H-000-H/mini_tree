/**
 * @file flash_bridge.h
 * @author H-000-H
 * @brief Flash VFS 到 mini-log / mini-ota 的薄转发层 (统一走 device_ioctl)
 * @note  板级仅需实现唯一一份 hal_flash 并在 DTS 中声明 mt-flash 分区节点；
 *        上层通过本文件将对应的 struct device * 句柄绑定到 mini-log / mini-ota 槽位。
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#ifndef SYSTEM_FLASH_BRIDGE_H
#define SYSTEM_FLASH_BRIDGE_H

#include "compiler_compat.h"
#include "status.h"

struct device;

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief mini-ota 分区设备映射表 (对应 bootutil/inc/flash.h 的 4 个槽位)
 * @note  未使用的槽位可置为 NULL; 至少需提供一个有效分区设备。
 */
struct mini_ota_flash_map {
	struct device *image0;	   /**< FLASH_AREA_ID_IMAGE_0 */
	struct device *image1;	   /**< FLASH_AREA_ID_IMAGE_1 */
	struct device *bootloader; /**< FLASH_AREA_ID_BOOTLOADER */
	struct device *state;	   /**< FLASH_AREA_ID_STATE */
};

/**
 * @brief 将 vfs-flash 分区设备绑定到 mini-log (通过 FLASH_CMD_* ioctl 转发)
 * @param[in] flash_dev DTS 中声明的 mt-flash 日志分区设备句柄
 * @return MINI_OK 成功; MINI_ERR_INVAL 参数或分区几何非法; MINI_ERR_NOTSUPP 未启用日志 Flash;
 *         其他负数错误码
 */
mt_err_t mini_log_flash_bind_dev(struct device *flash_dev) MINI_WARN_UNUSED_RESULT;

/**
 * @brief 将 vfs-flash 分区设备表绑定到 mini-ota (通过 FLASH_CMD_* ioctl 转发)
 * @param[in] map 分区槽位到 mt-flash 设备句柄的映射表
 * @return MINI_OK 成功; MINI_ERR_INVAL 参数非法; MINI_ERR_NOTSUPP 未启用 mini-ota;
 *         其他负数错误码
 */
mt_err_t mini_ota_flash_bind_devs(const struct mini_ota_flash_map *map) MINI_WARN_UNUSED_RESULT;

#ifdef __cplusplus
}
#endif

#endif /* SYSTEM_FLASH_BRIDGE_H */
