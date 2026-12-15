/**
 * @file board_define_usb.h
 * @author H-000-H
 * @brief USB Device VFS 板级池容量宏 (由 dtc-lite 按 DTS 节点数自动派生)
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#ifndef BOARD_DEFINE_USB_H
#define BOARD_DEFINE_USB_H

#if defined(__has_include)
#if __has_include("dt_config_gen.h")
#include "dt_config_gen.h"
#endif
#endif

/* 控制器节点: compatible = "mt-usb" */
#ifndef DTC_GEN_COUNT_MT_USB
#define DTC_GEN_COUNT_MT_USB 1
#endif
#ifndef USB_VFS_CTRL_COUNT
#define USB_VFS_CTRL_COUNT ((DTC_GEN_COUNT_MT_USB) > 0 ? (DTC_GEN_COUNT_MT_USB) : 1)
#endif

/* 功能接口子节点: CDC-ACM / CDC-ECM / HID */
#ifndef DTC_GEN_COUNT_MT_USB_CDC_ACM
#define DTC_GEN_COUNT_MT_USB_CDC_ACM 1
#endif
#ifndef DTC_GEN_COUNT_MT_USB_CDC_ECM
#define DTC_GEN_COUNT_MT_USB_CDC_ECM 1
#endif
#ifndef DTC_GEN_COUNT_MT_USB_HID
#define DTC_GEN_COUNT_MT_USB_HID 1
#endif

#define USB_VFS_RAW_CLIENT_SUM \
	(DTC_GEN_COUNT_MT_USB_CDC_ACM + DTC_GEN_COUNT_MT_USB_CDC_ECM + DTC_GEN_COUNT_MT_USB_HID)

#ifndef USB_VFS_CLIENT_COUNT
#define USB_VFS_CLIENT_COUNT ((USB_VFS_RAW_CLIENT_SUM) > 0 ? (USB_VFS_RAW_CLIENT_SUM) : 1)
#endif

#endif /* BOARD_DEFINE_USB_H */
