/**
 * @file hal_usb.c
 * @author H-000-H
 * @brief USB Device HAL 弱桩实现
 * @note  移植约定:
 *        - 开启 CONFIG_USB_TINYUSB=y (默认) 时: 板级只需强覆盖本文件前半部分的 4 个硬件钩子
 *          (hal_usb_hw_init / hal_usb_hw_deinit / hal_usb_irq_enable / hal_usb_irq_disable),
 *          并在芯片 USB ISR 中调用 hal_usb_irq_handler(rhport)。
 *        - 关闭 CONFIG_USB_TINYUSB 时: 板级可一并强覆盖后半部分的协议栈与 CDC/NET/HID 数据面钩子,
 *          以无缝接入原厂 USB 库 (如沁恒 USBHS) 或 CherryUSB。
 * @copyright SPDX-License-Identifier: Apache-2.0
 
 *
 * +--------------------------------------------------------------------------------------------------+
 * | VFS (vfs-usb.c) DTS -> HAL 字段映射                                                              |
 * +------+---------------------------------------------+---------------------------------------------+
 * | 级别 | DTS 属性                                    | HAL 配置字段                                |
 * +------+---------------------------------------------+---------------------------------------------+
 * | 必选 | usb-base / rhport (或 reg)                  | cfg.usb_base / cfg.rhport                   |
 * | 可选 | irqn / high-speed / vbus-sense / dma-enable | cfg.{irqn,high_speed,vbus_sense,dma_enable} |
 * | 可选 | dp-{port,pin,af} / dm-{port,pin,af}         | cfg.dp.* / cfg.dm.*                         |
 * +------+---------------------------------------------+---------------------------------------------+
 */

#include "hal_usb.h"

#include "compiler_compat.h"
#include "config.h"
#include "status.h"

#if defined(ESP_PLATFORM)
/* ESP-IDF 构建: hal_* 由板级组件提供 strong 实现, 缺失直接链接报错。 */
#else

/* -------------------------------------------------------------------------- */
/* 1. 板级硬件控制器钩子 (所有平台覆盖)                                        */
/* -------------------------------------------------------------------------- */

/**
 * @brief 初始化 USB 控制器底层时钟、PHY 与可选引脚
 * @note  平台内部约定:
 *        - 应做: dev==NULL 或 cfg==NULL 返回 MINI_ERR_INVAL; 缓存 cfg 到 dev->cfg, 开启 USB 时钟/电源域/PHY;
 *          仅当 cfg->dp.port != 0 / cfg->dm.port != 0 时配置对应 GPIO AF (专用 USB PHY 引脚无需操作 GPIO);
 *          成功后置 dev->hw_inited = 1。
 *        - 不应做: 不得在此使能 USB NVIC/PLIC 中断 (由协议栈就绪后的 hal_usb_irq_enable 负责),
 *          也不得在此提前拉高 D+ 上拉或启动协议栈枚举。
 */
MINI_WEAK mt_err_t hal_usb_hw_init(struct hal_usb_dev *dev, const struct hal_usb_config *cfg)
{
	MINI_UNUSED_PARAM(dev);
	MINI_UNUSED_PARAM(cfg);
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 反初始化 USB 控制器底层硬件
 * @note  平台内部约定:
 *        - 应做: dev==NULL 返回 MINI_ERR_INVAL; 关闭 USB PHY/外设时钟并恢复已配置的 GPIO, 清零 dev->hw_inited。
 *        - 不应做: 不得在未调用 hal_usb_irq_disable 屏蔽中断前直接断电关钟。
 */
MINI_WEAK mt_err_t hal_usb_hw_deinit(struct hal_usb_dev *dev)
{
	MINI_UNUSED_PARAM(dev);
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 使能 USB 控制器中断线
 * @note  平台内部约定:
 *        - 应做: dev==NULL 返回 MINI_ERR_INVAL; 按 dev->cfg.irqn 配置合适优先级 (RTOS 下须低于内核可管理阈值)
 *          并使能 NVIC/PLIC 中断。
 *        - 不应做: 不得在硬件与协议栈未完成初始化前调用。
 */
MINI_WEAK mt_err_t hal_usb_irq_enable(const struct hal_usb_dev *dev)
{
	MINI_UNUSED_PARAM(dev);
	return MINI_OK;
}

/**
 * @brief 屏蔽 USB 控制器中断线
 * @note  平台内部约定:
 *        - 应做: dev==NULL 返回 MINI_ERR_INVAL; 在 NVIC/PLIC 中屏蔽 dev->cfg.irqn。
 *        - 不应做: 不得清空 dev->cfg 配置快照。
 */
MINI_WEAK mt_err_t hal_usb_irq_disable(const struct hal_usb_dev *dev)
{
	MINI_UNUSED_PARAM(dev);
	return MINI_OK;
}

#if !defined(CONFIG_USB_TINYUSB)
/* -------------------------------------------------------------------------- */
/* 2. 自定义协议栈与数据面弱桩 (仅关闭 CONFIG_USB_TINYUSB 时生效)              */
/* -------------------------------------------------------------------------- */

/**
 * @brief 启动自定义 USB Device 协议栈
 * @note  平台内部约定:
 *        - 应做: 初始化控制器端点/描述符状态机, RTOS 下如需后台线程在此惰性启动; 成功后置 dev->stack_up = 1。
 *        - 不应做: 不得在内部死循环阻塞 probe 流程。
 */
MINI_WEAK mt_err_t hal_usb_stack_init(struct hal_usb_dev *dev)
{
	MINI_UNUSED_PARAM(dev);
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 停止并反初始化自定义 USB Device 协议栈
 * @note  平台内部约定:
 *        - 应做: 断开软连接 (pull-up)、释放端点状态, 清零 dev->stack_up。
 *        - 不应做: 不得在此重复关闭底层时钟 (由 hal_usb_hw_deinit 负责)。
 */
MINI_WEAK mt_err_t hal_usb_stack_deinit(struct hal_usb_dev *dev)
{
	MINI_UNUSED_PARAM(dev);
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief USB 硬件中断顶半部入口
 * @note  平台内部约定:
 *        - 应做: 清中断标志、投递端点事件并通过注册的 hal_usb_event_cb_t 发出 RX_READY/TX_READY/CONN_CHG 通知。
 *        - 不应做: 不得在 ISR 中执行耗时拷贝或阻塞等待。
 */
MINI_WEAK void hal_usb_irq_handler(uint8_t rhport)
{
	MINI_UNUSED_PARAM(rhport);
}

/**
 * @brief 裸机主循环非阻塞推进钩子
 * @note  平台内部约定:
 *        - 应做: 裸机下非阻塞消费挂起的 USB 控制/端点事件; RTOS 下若有独立守护线程则直接返回。
 *        - 不应做: 严禁忙等轮询或使用 delay。
 */
MINI_WEAK void hal_usb_poll(void)
{
}

MINI_WEAK bool hal_usb_is_ready(uint8_t rhport)
{
	MINI_UNUSED_PARAM(rhport);
	return false;
}

MINI_WEAK mt_err_t hal_usb_register_event_cb(uint8_t rhport, enum hal_usb_class cls, uint8_t itf,
					     hal_usb_event_cb_t cb, void *ctx)
{
	MINI_UNUSED_PARAM(rhport);
	MINI_UNUSED_PARAM(cls);
	MINI_UNUSED_PARAM(itf);
	MINI_UNUSED_PARAM(cb);
	MINI_UNUSED_PARAM(ctx);
	return MINI_ERR_NOTSUPP;
}

MINI_WEAK bool hal_usb_cdc_is_connected(uint8_t rhport, uint8_t itf)
{
	MINI_UNUSED_PARAM(rhport);
	MINI_UNUSED_PARAM(itf);
	return false;
}

MINI_WEAK size_t hal_usb_cdc_write_avail(uint8_t rhport, uint8_t itf)
{
	MINI_UNUSED_PARAM(rhport);
	MINI_UNUSED_PARAM(itf);
	return 0U;
}

/**
 * @brief CDC-ACM 非阻塞写入
 * @note  平台内部约定:
 *        - 应做: 仅写入当前发送缓冲可容纳的字节并触发端点发送, 立即返回实际写入字节数 (>= 0);
 *          缓冲已满时返回 0, 待端点发送完成回调触发 HAL_USB_EVT_TX_READY 唤醒上层信号量。
 *        - 不应做: 严禁在此忙等端点空闲或在调用线程重入协议栈主状态机。
 */
MINI_WEAK int hal_usb_cdc_write(uint8_t rhport, uint8_t itf, const void *buf, size_t len)
{
	MINI_UNUSED_PARAM(rhport);
	MINI_UNUSED_PARAM(itf);
	MINI_UNUSED_PARAM(buf);
	MINI_UNUSED_PARAM(len);
	return MINI_ERR_NOTSUPP;
}

MINI_WEAK size_t hal_usb_cdc_read_avail(uint8_t rhport, uint8_t itf)
{
	MINI_UNUSED_PARAM(rhport);
	MINI_UNUSED_PARAM(itf);
	return 0U;
}

/**
 * @brief CDC-ACM 非阻塞读取
 * @note  平台内部约定:
 *        - 应做: 读取接收缓冲中当前已有字节并立即返回 (>= 0); 无数据时返回 0。
 *        - 不应做: 严禁在此轮询死等主机下发数据。
 */
MINI_WEAK int hal_usb_cdc_read(uint8_t rhport, uint8_t itf, void *buf, size_t len)
{
	MINI_UNUSED_PARAM(rhport);
	MINI_UNUSED_PARAM(itf);
	MINI_UNUSED_PARAM(buf);
	MINI_UNUSED_PARAM(len);
	return MINI_ERR_NOTSUPP;
}

MINI_WEAK mt_err_t hal_usb_net_set_mac(uint8_t rhport, uint8_t itf,
				       const uint8_t dev_mac[HAL_USB_MAC_LEN])
{
	MINI_UNUSED_PARAM(rhport);
	MINI_UNUSED_PARAM(itf);
	MINI_UNUSED_PARAM(dev_mac);
	return MINI_ERR_NOTSUPP;
}

MINI_WEAK mt_err_t hal_usb_net_get_mac(uint8_t rhport, uint8_t itf,
				       uint8_t out_mac[HAL_USB_MAC_LEN])
{
	MINI_UNUSED_PARAM(rhport);
	MINI_UNUSED_PARAM(itf);
	MINI_UNUSED_PARAM(out_mac);
	return MINI_ERR_NOTSUPP;
}

MINI_WEAK uint16_t hal_usb_net_get_mtu(uint8_t rhport, uint8_t itf)
{
	MINI_UNUSED_PARAM(rhport);
	MINI_UNUSED_PARAM(itf);
	return HAL_USB_DEFAULT_MTU;
}

MINI_WEAK bool hal_usb_net_is_link_up(uint8_t rhport, uint8_t itf)
{
	MINI_UNUSED_PARAM(rhport);
	MINI_UNUSED_PARAM(itf);
	return false;
}

/**
 * @brief USB 虚拟网卡非阻塞发帧
 * @note  平台内部约定:
 *        - 应做: 将完整以太网帧投递至发送队列或空闲 IN 端点后立即返回 MINI_OK;
 *          若队列已满则返回 MINI_ERR_AGAIN, 待发送完成触发 HAL_USB_EVT_TX_READY 唤醒上层。
 *        - 不应做: 严禁在内部自旋或调用 mini_wfi() 等待端点。
 */
MINI_WEAK mt_err_t hal_usb_net_send(uint8_t rhport, uint8_t itf, const void *frame, size_t len)
{
	MINI_UNUSED_PARAM(rhport);
	MINI_UNUSED_PARAM(itf);
	MINI_UNUSED_PARAM(frame);
	MINI_UNUSED_PARAM(len);
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief USB 虚拟网卡非阻塞收帧
 * @note  平台内部约定:
 *        - 应做: 队列为空立即返回 0; 有帧但 max_len 不足则丢弃并返回 MINI_ERR_NOSPC;
 *          正常弹出整帧返回帧字节数 (> 0) 并重新使能 OUT 端点接收。
 *        - 不应做: 严禁在此阻塞或轮询等待。
 */
MINI_WEAK int hal_usb_net_recv(uint8_t rhport, uint8_t itf, void *frame, size_t max_len)
{
	MINI_UNUSED_PARAM(rhport);
	MINI_UNUSED_PARAM(itf);
	MINI_UNUSED_PARAM(frame);
	MINI_UNUSED_PARAM(max_len);
	return MINI_ERR_NOTSUPP;
}

MINI_WEAK bool hal_usb_hid_is_ready(uint8_t rhport, uint8_t itf)
{
	MINI_UNUSED_PARAM(rhport);
	MINI_UNUSED_PARAM(itf);
	return false;
}

MINI_WEAK mt_err_t hal_usb_hid_write_report(uint8_t rhport, uint8_t itf, uint8_t report_id,
					    const void *report, size_t len)
{
	MINI_UNUSED_PARAM(rhport);
	MINI_UNUSED_PARAM(itf);
	MINI_UNUSED_PARAM(report_id);
	MINI_UNUSED_PARAM(report);
	MINI_UNUSED_PARAM(len);
	return MINI_ERR_NOTSUPP;
}

MINI_WEAK int hal_usb_hid_read_report(uint8_t rhport, uint8_t itf, void *report, size_t max_len,
				      uint8_t *out_report_id)
{
	MINI_UNUSED_PARAM(rhport);
	MINI_UNUSED_PARAM(itf);
	MINI_UNUSED_PARAM(report);
	MINI_UNUSED_PARAM(max_len);
	MINI_UNUSED_PARAM(out_report_id);
	return MINI_ERR_NOTSUPP;
}
#endif /* !CONFIG_USB_TINYUSB */

#endif /* !ESP_PLATFORM */
