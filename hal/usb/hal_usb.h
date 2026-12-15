/**
 * @file hal_usb.h
 * @author H-000-H
 * @brief USB Device HAL — 板级硬件钩子 + 可插拔协议栈数据面契约 (默认内置 TinyUSB 实现)
 * @note  分层:
 *        - 板级始终只需实现 4 个底层硬件钩子 (hal_usb_hw_init/deinit, hal_usb_irq_enable/disable)
 *          并在芯片 USB ISR 中调用 hal_usb_irq_handler(rhport)。
 *        - 开启 CONFIG_USB_TINYUSB=y 时, 协议栈与 CDC/NET/HID 数据面由 hal_usb_tusb.c 自动提供;
 *        - 关闭 CONFIG_USB_TINYUSB 时, 板级可用原厂 USB 库或 CherryUSB 强覆盖协议栈与数据面钩子。
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#ifndef HAL_USB_H
#define HAL_USB_H

#include "compiler_compat.h"
#include "status.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HAL_USB_MAC_LEN		   6U
#define HAL_USB_DEFAULT_MTU	   1514U
#define HAL_USB_HID_MAX_REPORT	   64U
#define HAL_USB_MAX_RHPORTS	   2U
#define HAL_USB_MAX_ITF_PER_CLASS  4U

/** @brief USB Device 功能类 */
enum hal_usb_class {
	HAL_USB_CLASS_CDC = 0, /**< CDC-ACM 虚拟串口 */
	HAL_USB_CLASS_NET = 1, /**< CDC-ECM / RNDIS / NCM 虚拟网卡 */
	HAL_USB_CLASS_HID = 2, /**< HID 人机接口 (支持双向 IN/OUT Report) */
	HAL_USB_CLASS_COUNT
};

/** @brief USB 类异步事件位掩码 (由协议栈回调触发, 唤醒 VFS 阻塞原语) */
#define HAL_USB_EVT_RX_READY (1U << 0) /**< 收到新数据 / 以太网帧 / HID OUT Report */
#define HAL_USB_EVT_TX_READY (1U << 1) /**< 发送完成或发送队列腾出空间 */
#define HAL_USB_EVT_CONN_CHG (1U << 2) /**< 枚举 / 终端连接 / 挂起状态变化 */

/**
 * @brief USB 类事件回调函数签名
 * @param[in] rhport 控制器根口号
 * @param[in] cls    功能类
 * @param[in] itf    同类功能接口索引 (0, 1, ...)
 * @param[in] events HAL_USB_EVT_* 位掩码
 * @param[in] ctx    注册时绑定的调用方上下文
 */
typedef void (*hal_usb_event_cb_t)(uint8_t rhport, enum hal_usb_class cls, uint8_t itf,
				   uint32_t events, void *ctx);

/**
 * @brief 可选 USB 引脚配置 (专用 USB PHY 引脚芯片将 port 留 0 即可)
 */
struct hal_usb_pin_cfg {
	uintptr_t port; /**< GPIOx_BASE; 0 表示专用 PHY 引脚无需配置常规 GPIO AF */
	uint32_t  pin;	/**< GPIO_PIN_x */
	uint32_t  af;	/**< 复用功能号 */
};

/**
 * @brief USB 控制器硬件配置 (DTS 直投)
 */
struct hal_usb_config {
	uintptr_t	       usb_base;   /**< USB 控制器外设寄存器基址 */
	uint8_t		       rhport;	   /**< 协议栈根口号 (0, 1, ...) */
	uint8_t		       high_speed; /**< 0=Full-Speed, 1=High-Speed */
	uint8_t		       vbus_sense; /**< 0=不检测 VBUS, 1=启用硬件 VBUS 检测 */
	uint8_t		       dma_enable; /**< 0=FIFO/Slave, 1=启用控制器内建 DMA */
	int		       irqn;	   /**< USB 中断号 */
	struct hal_usb_pin_cfg dp;	   /**< 可选 D+ 引脚 (port=0 忽略) */
	struct hal_usb_pin_cfg dm;	   /**< 可选 D- 引脚 (port=0 忽略) */
};

/**
 * @brief USB 控制器运行时对象 (由 VFS 控制器节点持有)
 */
struct hal_usb_dev {
	struct hal_usb_config cfg;	 /**< 配置快照 */
	void		     *priv;	 /**< 板级或协议栈私有上下文 */
	uint8_t		      hw_inited; /**< 底层硬件已初始化标志 */
	uint8_t		      stack_up;	 /**< 协议栈已启动标志 */
};

/* -------------------------------------------------------------------------- */
/* 1. 板级硬件控制器钩子 (所有平台必选实现)                                    */
/* -------------------------------------------------------------------------- */
mt_err_t hal_usb_hw_init(struct hal_usb_dev	   *dev,
			 const struct hal_usb_config *cfg) MINI_WARN_UNUSED_RESULT;
mt_err_t hal_usb_hw_deinit(struct hal_usb_dev *dev) MINI_WARN_UNUSED_RESULT;
mt_err_t hal_usb_irq_enable(const struct hal_usb_dev *dev) MINI_WARN_UNUSED_RESULT;
mt_err_t hal_usb_irq_disable(const struct hal_usb_dev *dev) MINI_WARN_UNUSED_RESULT;

/* -------------------------------------------------------------------------- */
/* 2. 协议栈生命周期、中断入口与事件推进 (CONFIG_USB_TINYUSB=y 时内置实现)      */
/* -------------------------------------------------------------------------- */
mt_err_t hal_usb_stack_init(struct hal_usb_dev *dev) MINI_WARN_UNUSED_RESULT;
mt_err_t hal_usb_stack_deinit(struct hal_usb_dev *dev) MINI_WARN_UNUSED_RESULT;

/**
 * @brief USB 硬件中断统一入口 (由板级 USB ISR 直接调用)
 * @param[in] rhport 触发中断的控制器根口号
 */
void hal_usb_irq_handler(uint8_t rhport);

/**
 * @brief 裸机主循环非阻塞推进钩子 (RTOS 下由专用守护线程事件驱动, 本函数自动空操作)
 */
void hal_usb_poll(void);

bool	 hal_usb_is_ready(uint8_t rhport);
mt_err_t hal_usb_register_event_cb(uint8_t rhport, enum hal_usb_class cls, uint8_t itf,
				   hal_usb_event_cb_t cb, void *ctx);

/* -------------------------------------------------------------------------- */
/* 3. CDC-ACM 非阻塞数据面原语                                                 */
/* -------------------------------------------------------------------------- */
bool   hal_usb_cdc_is_connected(uint8_t rhport, uint8_t itf);
size_t hal_usb_cdc_write_avail(uint8_t rhport, uint8_t itf);
int    hal_usb_cdc_write(uint8_t rhport, uint8_t itf, const void *buf, size_t len);
size_t hal_usb_cdc_read_avail(uint8_t rhport, uint8_t itf);
int    hal_usb_cdc_read(uint8_t rhport, uint8_t itf, void *buf, size_t len);

/* -------------------------------------------------------------------------- */
/* 4. CDC-ECM / RNDIS / NCM 虚拟网卡非阻塞数据面原语                           */
/* -------------------------------------------------------------------------- */
mt_err_t hal_usb_net_set_mac(uint8_t rhport, uint8_t itf, const uint8_t dev_mac[HAL_USB_MAC_LEN]);
mt_err_t hal_usb_net_get_mac(uint8_t rhport, uint8_t itf, uint8_t out_mac[HAL_USB_MAC_LEN]);
uint16_t hal_usb_net_get_mtu(uint8_t rhport, uint8_t itf);
bool	 hal_usb_net_is_link_up(uint8_t rhport, uint8_t itf);
mt_err_t hal_usb_net_send(uint8_t rhport, uint8_t itf, const void *frame,
			  size_t len) MINI_WARN_UNUSED_RESULT;
int	 hal_usb_net_recv(uint8_t rhport, uint8_t itf, void *frame, size_t max_len);

/* -------------------------------------------------------------------------- */
/* 5. HID 双向 Report 非阻塞数据面原语                                         */
/* -------------------------------------------------------------------------- */
bool	 hal_usb_hid_is_ready(uint8_t rhport, uint8_t itf);
mt_err_t hal_usb_hid_write_report(uint8_t rhport, uint8_t itf, uint8_t report_id,
				  const void *report, size_t len) MINI_WARN_UNUSED_RESULT;
int	 hal_usb_hid_read_report(uint8_t rhport, uint8_t itf, void *report, size_t max_len,
				 uint8_t *out_report_id);

#ifdef __cplusplus
}
#endif

#endif /* HAL_USB_H */
