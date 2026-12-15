/**
 * @file vfs-usb.h
 * @author H-000-H
 * @brief USB Device VFS 头文件 — 控制器 ("mt-usb") + 功能类接口 ("mt-usb-cdc-acm" / "mt-usb-cdc-ecm" / "mt-usb-hid")
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#ifndef USB_VFS_H
#define USB_VFS_H

#include "compiler_compat.h"
#include "device.h"
#include "hal_usb.h"
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* -------------------------------------------------------------------------- */
/* ioctl 命令集                                                               */
/* -------------------------------------------------------------------------- */
#define USB_CMD_BASE MINI_MAGIC_REGISTER(USB)

/** 查询当前接口枚举与连接状态: arg = struct vfs_usb_status* */
#define USB_CMD_GET_STATUS (USB_CMD_BASE + 0x01)
/** 读取 USB 虚拟网卡设备侧 MAC: arg = uint8_t[6] (仅 mt-usb-cdc-ecm) */
#define USB_CMD_GET_MAC (USB_CMD_BASE + 0x02)
/** 读取 USB 虚拟网卡二层最大帧长 (含 14B 以太网头): arg = uint16_t* (仅 mt-usb-cdc-ecm) */
#define USB_CMD_GET_MTU (USB_CMD_BASE + 0x03)
/** 设置 HID 后续 write 使用的默认 Report ID: arg = const uint8_t* (仅 mt-usb-hid) */
#define USB_CMD_SET_REPORT_ID (USB_CMD_BASE + 0x04)
/** 读取 HID 最近一次接收或当前设置的 Report ID: arg = uint8_t* (仅 mt-usb-hid) */
#define USB_CMD_GET_REPORT_ID (USB_CMD_BASE + 0x05)

#define USB_CMD_COUNT 5

/**
 * @brief USB 接口运行状态快照 (USB_CMD_GET_STATUS)
 */
struct vfs_usb_status {
	uint8_t mounted;   /**< 1=USB 设备已完成主机枚举且未挂起 */
	uint8_t connected; /**< 1=当前功能类接口已就绪可收发 */
	uint8_t rhport;	   /**< 所属控制器根口号 */
	uint8_t itf;	   /**< 同类功能接口索引 */
};

mt_err_t vfs_usb_ctrl_probe(struct device *pdev) MINI_WARN_UNUSED_RESULT;
mt_err_t vfs_usb_ctrl_remove(struct device *pdev) MINI_WARN_UNUSED_RESULT;
mt_err_t vfs_usb_cdc_probe(struct device *pdev) MINI_WARN_UNUSED_RESULT;
mt_err_t vfs_usb_ecm_probe(struct device *pdev) MINI_WARN_UNUSED_RESULT;
mt_err_t vfs_usb_hid_probe(struct device *pdev) MINI_WARN_UNUSED_RESULT;
mt_err_t vfs_usb_client_remove(struct device *pdev) MINI_WARN_UNUSED_RESULT;

#ifdef __cplusplus
}
#endif

#endif /* USB_VFS_H */
