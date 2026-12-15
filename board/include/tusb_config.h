/**
 * @file tusb_config.h
 * @author H-000-H
 * @brief TinyUSB Device 协议栈配置头 (由 Kconfig + DTS 节点数自动派生)
 * @note  1. 芯片目标: CFG_TUSB_MCU = CONFIG_USB_TUSB_MCU
 *        2. OS 适配: 裸机走 OPT_OS_NONE; 所有 RTOS (mini-os / FreeRTOS / RT-Thread / ESP-IDF)
 *           统一走 OPT_OS_CUSTOM (tusb_os_custom.h)
 *        3. Class 数量: CDC / HID 实例数按 Kconfig 与 DTS 节点数自动取较大值, 原生支持多串口/多 HID
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#ifndef TUSB_CONFIG_H_
#define TUSB_CONFIG_H_

#ifdef __cplusplus
extern "C" {
#endif

#include "board_define_usb.h"
#include "config.h" /* IWYU pragma: keep */

/* -------------------------------------------------------------------------- */
/* 1. 硬件芯片平台与操作系统适配                                              */
/* -------------------------------------------------------------------------- */
#if defined(CONFIG_USB_TINYUSB) && (!defined(CONFIG_USB_TUSB_MCU) || (CONFIG_USB_TUSB_MCU == 0)) && \
	!defined(CFG_TUSB_MCU)
#error "CONFIG_USB_TUSB_MCU 未配置: 启用 CONFIG_USB_TINYUSB 必须设为目标芯片的 OPT_MCU_* 值 (如 STM32F4=304 / STM32H7=306 / ESP32-S3=901 / RP2040=1100 / CH32V307=2200); 若使用原厂库而非 TinyUSB, 请关闭 CONFIG_USB_TINYUSB。"
#endif

#ifndef CFG_TUSB_MCU
#define CFG_TUSB_MCU CONFIG_USB_TUSB_MCU
#endif

#ifndef CFG_TUSB_OS
#if defined(CONFIG_OS_BARE)
#define CFG_TUSB_OS OPT_OS_NONE
#else
#define CFG_TUSB_OS OPT_OS_CUSTOM
#endif
#endif

#ifndef CFG_TUSB_DEBUG
#ifdef CONFIG_USB_TUSB_DEBUG
#define CFG_TUSB_DEBUG CONFIG_USB_TUSB_DEBUG
#else
#define CFG_TUSB_DEBUG 0
#endif
#endif

/* -------------------------------------------------------------------------- */
/* 2. Device 端口速度与运行模式                                               */
/* -------------------------------------------------------------------------- */
#if defined(CONFIG_USB_RHPORT0_SPEED_HIGH)
#define CFG_USB_RHPORT0_SPEED_BITS OPT_MODE_HIGH_SPEED
#elif defined(CONFIG_USB_RHPORT0_SPEED_FULL)
#define CFG_USB_RHPORT0_SPEED_BITS OPT_MODE_FULL_SPEED
#else
#define CFG_USB_RHPORT0_SPEED_BITS OPT_MODE_DEFAULT_SPEED
#endif

#ifndef CFG_TUSB_RHPORT0_MODE
#define CFG_TUSB_RHPORT0_MODE (OPT_MODE_DEVICE | CFG_USB_RHPORT0_SPEED_BITS)
#endif

#ifndef CFG_TUD_ENABLED
#define CFG_TUD_ENABLED 1
#endif

#ifndef CFG_TUH_ENABLED
#define CFG_TUH_ENABLED 0
#endif

/* -------------------------------------------------------------------------- */
/* 3. Device 控制端点与内存对齐                                               */
/* -------------------------------------------------------------------------- */
#ifndef CFG_TUD_ENDPOINT0_SIZE
#define CFG_TUD_ENDPOINT0_SIZE 64
#endif

#ifndef CFG_TUSB_MEM_SECTION
#define CFG_TUSB_MEM_SECTION
#endif

#ifndef CFG_TUSB_MEM_ALIGN
#define CFG_TUSB_MEM_ALIGN TU_ATTR_ALIGNED(4)
#endif

/* -------------------------------------------------------------------------- */
/* 4. 标准设备 Class 使能与多实例容量                                         */
/* -------------------------------------------------------------------------- */
#ifndef CFG_TUD_MSC
#ifdef CONFIG_USB_MSC
#define CFG_TUD_MSC CONFIG_USB_MSC
#else
#define CFG_TUD_MSC 0
#endif
#endif

#ifndef CFG_TUD_VENDOR
#ifdef CONFIG_USB_VENDOR
#define CFG_TUD_VENDOR CONFIG_USB_VENDOR
#else
#define CFG_TUD_VENDOR 0
#endif
#endif

#ifndef CFG_TUD_HID
#if defined(CONFIG_USB_HID) && CONFIG_USB_HID
#if defined(CONFIG_USB_HID_COUNT) && (CONFIG_USB_HID_COUNT > DTC_GEN_COUNT_MT_USB_HID)
#define CFG_TUD_HID CONFIG_USB_HID_COUNT
#elif (DTC_GEN_COUNT_MT_USB_HID > 0)
#define CFG_TUD_HID DTC_GEN_COUNT_MT_USB_HID
#else
#define CFG_TUD_HID 1
#endif
#else
#define CFG_TUD_HID 0
#endif
#endif

#ifndef CFG_TUD_HID_EP_BUFSIZE
#define CFG_TUD_HID_EP_BUFSIZE 64
#endif

#ifndef CFG_TUD_CDC
#if defined(CONFIG_USB_CDC) && CONFIG_USB_CDC
#if defined(CONFIG_USB_CDC_COUNT) && (CONFIG_USB_CDC_COUNT > DTC_GEN_COUNT_MT_USB_CDC_ACM)
#define CFG_TUD_CDC CONFIG_USB_CDC_COUNT
#elif (DTC_GEN_COUNT_MT_USB_CDC_ACM > 0)
#define CFG_TUD_CDC DTC_GEN_COUNT_MT_USB_CDC_ACM
#else
#define CFG_TUD_CDC 1
#endif
#else
#define CFG_TUD_CDC 0
#endif
#endif

#if CFG_TUD_CDC
#ifdef CONFIG_USB_CDC_RX_BUFSIZE
#define CFG_TUD_CDC_RX_BUFSIZE CONFIG_USB_CDC_RX_BUFSIZE
#else
#define CFG_TUD_CDC_RX_BUFSIZE 256
#endif
#ifdef CONFIG_USB_CDC_TX_BUFSIZE
#define CFG_TUD_CDC_TX_BUFSIZE CONFIG_USB_CDC_TX_BUFSIZE
#else
#define CFG_TUD_CDC_TX_BUFSIZE 256
#endif
#ifdef CONFIG_USB_CDC_EP_BUFSIZE
#define CFG_TUD_CDC_EP_BUFSIZE CONFIG_USB_CDC_EP_BUFSIZE
#else
#define CFG_TUD_CDC_EP_BUFSIZE 64
#endif
#endif

/* -------------------------------------------------------------------------- */
/* 5. 网络 Class (ECM/RNDIS / NCM)                                            */
/* -------------------------------------------------------------------------- */
#if defined(CONFIG_USB_NET) && CONFIG_USB_NET
#if defined(CONFIG_USB_NET_NCM) && CONFIG_USB_NET_NCM
#define CFG_TUD_ECM_RNDIS 0
#define CFG_TUD_NCM 1
#else
#define CFG_TUD_ECM_RNDIS 1
#define CFG_TUD_NCM 0
#endif
#ifdef CONFIG_USB_NET_MTU
#define CFG_TUD_NET_MTU CONFIG_USB_NET_MTU
#else
#define CFG_TUD_NET_MTU 1514
#endif
#else
#define CFG_TUD_ECM_RNDIS 0
#define CFG_TUD_NCM 0
#endif

#ifdef __cplusplus
}
#endif

#endif /* TUSB_CONFIG_H_ */
