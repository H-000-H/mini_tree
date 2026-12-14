/**
 * @file usb_bus.h
 * @author H-000-H
 * @brief USB 总线 bus 层: DTS 精确池 + O(1) 句柄快路径 + CDC/ECM/HID 分类 I/O
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#ifndef USB_BUS_H
#define USB_BUS_H

#include "compiler_compat.h"
#include "hal_usb.h"
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct device;
struct usb_bus_client;

/** @brief USB class 客户端类型 (与 DTS compatible 对应) */
enum usb_client_class {
	USB_CLIENT_CDC = 0, /**< CDC ACM 虚拟串口 */
	USB_CLIENT_ECM = 1, /**< CDC-ECM 虚拟网卡 */
	USB_CLIENT_HID = 2, /**< HID */
};

/* -------------------------------------------------------------------------- */
/* Host API (VFS host 驱动调用) */
/* -------------------------------------------------------------------------- */
mt_err_t usb_bus_host_init(struct device		   *pdev,
			   const struct hal_usb_bus_config *cfg) MINI_WARN_UNUSED_RESULT;
mt_err_t usb_bus_host_deinit(struct device *pdev) MINI_WARN_UNUSED_RESULT;

/* -------------------------------------------------------------------------- */
/* Client API (VFS/驱动持 usb_bus_client* 句柄, O(1) 免查表) */
/* -------------------------------------------------------------------------- */
mt_err_t usb_bus_client_register(struct device *pdev, enum usb_client_class cls,
				 struct usb_bus_client **out) MINI_WARN_UNUSED_RESULT;
void	 usb_bus_client_unregister(struct usb_bus_client *client);

mt_err_t usb_bus_open(struct usb_bus_client *client) MINI_WARN_UNUSED_RESULT;
mt_err_t usb_bus_close(struct usb_bus_client *client) MINI_WARN_UNUSED_RESULT;

mt_err_t usb_bus_resolve_xfer_mode(struct usb_bus_client *client,
				   uint32_t		  xfer_mode) MINI_WARN_UNUSED_RESULT;

/**
 * @brief 推进 TinyUSB 事件队列 (主循环或调度任务周期调用)
 */
void usb_bus_task(void);

int usb_bus_cdc_write(struct usb_bus_client *client, const void *buf, size_t len,
		      uint32_t timeout_ms, uint32_t xfer_mode) MINI_WARN_UNUSED_RESULT;
int usb_bus_cdc_read(struct usb_bus_client *client, void *buf, size_t len, uint32_t timeout_ms,
		     uint32_t xfer_mode) MINI_WARN_UNUSED_RESULT;

int usb_bus_ecm_write(struct usb_bus_client *client, const void *frame, size_t len,
		      uint32_t timeout_ms, uint32_t xfer_mode) MINI_WARN_UNUSED_RESULT;
int usb_bus_ecm_read(struct usb_bus_client *client, void *frame, size_t len, uint32_t timeout_ms,
		     uint32_t xfer_mode) MINI_WARN_UNUSED_RESULT;

int usb_bus_hid_write(struct usb_bus_client *client, const void *report, size_t len,
		      uint32_t timeout_ms, uint32_t xfer_mode) MINI_WARN_UNUSED_RESULT;

#ifdef __cplusplus
}
#endif

#endif /* USB_BUS_H */