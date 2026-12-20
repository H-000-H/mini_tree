/**
 * @file vfs-usb.c
 * @author H-000-H
 * @brief USB Device VFS 实现 — 事件信号量阻塞同步 + 全双工读写解耦 + 多控制器/多接口支持
 * @note  分层: VFS (本文件) -> HAL USB (hal_usb.h, 默认内置 hal_usb_tusb.c 或板级强覆盖)
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "vfs-usb.h"

#include "board_define_usb.h"
#include "bus.h"
#include "compiler_compat.h"
#include "config.h"
#include "dev_lifecycle.h"
#include "device.h"
#include "driver.h"
#include "hal_amp.h"
#include "mini_backend.h"
#include "mini_slot.h"
#include "mini_time.h"
#include "status.h"
#include "system_log.h"

/* -------------------------------------------------------------------------- */
/* 1. USB 控制器节点 ("mt-usb") — 复用 bus_host_desc 做 O(1) 父子绑定与引用计数 */
/* -------------------------------------------------------------------------- */
struct vfs_usb_ctrl {
	struct bus_host_desc base; /**< 首成员: 统一父子绑定与子接口引用计数 */
	struct hal_usb_dev   usb;  /**< HAL 控制器对象 */
};

static struct vfs_usb_ctrl ctrl_items[USB_VFS_CTRL_COUNT] MINI_ALIGNED(4);
static uint8_t		   ctrl_used[(USB_VFS_CTRL_COUNT + 7) / 8] MINI_ALIGNED(4);
static struct bus_pool	   ctrl_pool;
static const char *const   ctrl_tag = "vfs_usb_ctrl";

/* -------------------------------------------------------------------------- */
/* 2. USB 功能类接口子节点 ("mt-usb-cdc-acm" / "mt-usb-cdc-ecm" / "mt-usb-hid") */
/* -------------------------------------------------------------------------- */
struct vfs_usb_client {
	struct bus_client_desc base;	       /**< 首成员: O(1) 指向父控制器 */
	struct file_operations ops;	       /**< VFS 操作表 */
	enum hal_usb_class     cls;	       /**< CDC / NET / HID */
	uint8_t		       rhport;	       /**< 所属控制器根口号 */
	uint8_t		       itf;	       /**< 同类接口号 (来自 DTS reg=<N>) */
	uint8_t		       tx_report_id;   /**< HID 发送默认 Report ID */
	uint8_t		       last_rx_rep_id; /**< HID 最近一次收到的 Report ID */
	volatile uint8_t       removing;       /**< 正在卸载标记 */
	uint16_t	       net_mtu;	       /**< NET 最大二层帧长 (放 u8 之后, 无空洞) */
#if !defined(CONFIG_OS_BARE)
	mini_sem_t  *rx_sem;
	mini_sem_t  *tx_sem;
	uint8_t	     rx_sem_buf[MINI_SEM_STORAGE_SIZE] MINI_ALIGNED(4);
	uint8_t	     tx_sem_buf[MINI_SEM_STORAGE_SIZE] MINI_ALIGNED(4);
#if !BOARD_VFS_LOCK_NONE
	mini_mutex_t *rx_lock;
	mini_mutex_t *tx_lock;
	uint8_t	     rx_lock_buf[MINI_MUTEX_STORAGE_SIZE] MINI_ALIGNED(4);
	uint8_t	     tx_lock_buf[MINI_MUTEX_STORAGE_SIZE] MINI_ALIGNED(4);
#endif
#endif
};

static struct vfs_usb_client client_items[USB_VFS_CLIENT_COUNT] MINI_ALIGNED(4);
static uint8_t		     client_used[(USB_VFS_CLIENT_COUNT + 7) / 8] MINI_ALIGNED(4);
static struct bus_pool	     client_pool;
static const char *const     client_tag = "vfs_usb_cli";

mini_pre_execution(MINI_PRE_EXEC_PRIO_RES_POOL) static void vfs_usb_pools_boot(void)
{
	bus_pool_init(&ctrl_pool, ctrl_items, ctrl_used, sizeof(ctrl_items[0]),
		      USB_VFS_CTRL_COUNT);
	bus_pool_init(&client_pool, client_items, client_used, sizeof(client_items[0]),
		      USB_VFS_CLIENT_COUNT);
}

/* -------------------------------------------------------------------------- */
/* 控制器 DTS 解析与生命周期                                                  */
/* -------------------------------------------------------------------------- */
static mt_err_t vfs_usb_ctrl_parse_dts(struct device *pdev, struct hal_usb_config *cfg)
{
	int rhport = 0;

	static const struct device_int_prop_desc usb_props[] = {
		{ "usb-base", offsetof(struct hal_usb_config, usb_base),
		  sizeof(((struct hal_usb_config *)0)->usb_base), 1U },
		{ "irqn", offsetof(struct hal_usb_config, irqn),
		  sizeof(((struct hal_usb_config *)0)->irqn), 0U },
		{ "high-speed", offsetof(struct hal_usb_config, high_speed),
		  sizeof(((struct hal_usb_config *)0)->high_speed), 0U },
		{ "vbus-sense", offsetof(struct hal_usb_config, vbus_sense),
		  sizeof(((struct hal_usb_config *)0)->vbus_sense), 0U },
		{ "dma-enable", offsetof(struct hal_usb_config, dma_enable),
		  sizeof(((struct hal_usb_config *)0)->dma_enable), 0U },
		{ "dp-port", offsetof(struct hal_usb_config, dp.port),
		  sizeof(((struct hal_usb_config *)0)->dp.port), 0U },
		{ "dp-pin", offsetof(struct hal_usb_config, dp.pin),
		  sizeof(((struct hal_usb_config *)0)->dp.pin), 0U },
		{ "dp-af", offsetof(struct hal_usb_config, dp.af),
		  sizeof(((struct hal_usb_config *)0)->dp.af), 0U },
		{ "dm-port", offsetof(struct hal_usb_config, dm.port),
		  sizeof(((struct hal_usb_config *)0)->dm.port), 0U },
		{ "dm-pin", offsetof(struct hal_usb_config, dm.pin),
		  sizeof(((struct hal_usb_config *)0)->dm.pin), 0U },
		{ "dm-af", offsetof(struct hal_usb_config, dm.af),
		  sizeof(((struct hal_usb_config *)0)->dm.af), 0U },
	};

	mini_mem_set(cfg, 0, sizeof(*cfg));
	if (device_read_int_props(pdev, usb_props, sizeof(usb_props) / sizeof(usb_props[0]), cfg) !=
	    MINI_OK)
		return MINI_ERR_INVAL;

	/* rhport / irqn / speed / vbus / dma 与 DP/DM 引脚全部可选 (专用 USB PHY 芯片无需填假 GPIO) */
	if (device_get_prop_int(pdev, "rhport", &rhport) != MINI_OK && pdev->node &&
	    pdev->node->reg_count > 0 && pdev->node->regs && pdev->node->regs[0].addr) {
		rhport = (int)pdev->node->regs[0].addr[0];
	}
	if (rhport < 0 || rhport >= (int)HAL_USB_MAX_RHPORTS)
		return MINI_ERR_INVAL;

	cfg->rhport	= (uint8_t)rhport;
	cfg->high_speed = (uint8_t)(cfg->high_speed ? 1U : 0U);
	cfg->vbus_sense = (uint8_t)(cfg->vbus_sense ? 1U : 0U);
	cfg->dma_enable = (uint8_t)(cfg->dma_enable ? 1U : 0U);
	return MINI_OK;
}

static mt_err_t vfs_usb_ctrl_hal_init(void *host_obj, int hw_idx, const void *cfg_ptr)
{
	struct vfs_usb_ctrl	    *ctrl = (struct vfs_usb_ctrl *)host_obj;
	const struct hal_usb_config *cfg  = (const struct hal_usb_config *)cfg_ptr;
	mt_err_t		     ret;

	MINI_UNUSED_PARAM(hw_idx);
	ctrl->usb.cfg = *cfg;

	ret = hal_usb_hw_init(&ctrl->usb, cfg);
	if (ret != MINI_OK)
		return ret;
	ctrl->usb.hw_inited = 1U;

	ret = hal_usb_stack_init(&ctrl->usb);
	if (ret != MINI_OK) {
		MINI_IGNORE_RESULT(hal_usb_hw_deinit(&ctrl->usb));
		ctrl->usb.hw_inited = 0U;
		return ret;
	}
	ctrl->usb.stack_up = 1U;

	ret = hal_usb_irq_enable(&ctrl->usb);
	if (ret != MINI_OK) {
		MINI_IGNORE_RESULT(hal_usb_stack_deinit(&ctrl->usb));
		MINI_IGNORE_RESULT(hal_usb_hw_deinit(&ctrl->usb));
		ctrl->usb.stack_up  = 0U;
		ctrl->usb.hw_inited = 0U;
		return ret;
	}
	return MINI_OK;
}

static mt_err_t vfs_usb_ctrl_hal_deinit(void *host_obj)
{
	struct vfs_usb_ctrl *ctrl = (struct vfs_usb_ctrl *)host_obj;

	MINI_IGNORE_RESULT(hal_usb_irq_disable(&ctrl->usb));
	if (ctrl->usb.stack_up) {
		MINI_IGNORE_RESULT(hal_usb_stack_deinit(&ctrl->usb));
		ctrl->usb.stack_up = 0U;
	}
	if (ctrl->usb.hw_inited) {
		mt_err_t ret	    = hal_usb_hw_deinit(&ctrl->usb);
		ctrl->usb.hw_inited = 0U;
		return ret;
	}
	return MINI_OK;
}

MINI_WEAK mt_err_t vfs_usb_ctrl_probe(struct device *pdev)
{
	struct hal_usb_config cfg;
	struct bus_host_desc *host_desc = NULL;
	mt_err_t	      ret;

	if (!pdev)
		return MINI_ERR_INVAL;

	MINI_IGNORE_RESULT(MINI_TREE_DEVICE_MAGIC_CREATE(usb, pdev));

	ret = vfs_usb_ctrl_parse_dts(pdev, &cfg);
	if (ret != MINI_OK)
		return ret;

	ret = bus_host_register(&ctrl_pool, pdev, BUS_TYPE_USB, vfs_usb_ctrl_hal_init, &cfg,
				&host_desc);
	if (ret != MINI_OK)
		return ret;

	MINI_IGNORE_RESULT(device_set_priv(pdev, host_desc));
	MT_LOG_INFO(ctrl_tag, "probe OK: %s (rhport=%u)", device_get_name(pdev),
		    (unsigned)cfg.rhport);
	return MINI_OK;
}

MINI_WEAK mt_err_t vfs_usb_ctrl_remove(struct device *pdev)
{
	struct dev_lifecycle *lc;
	mt_err_t	      ret;

	if (!pdev)
		return MINI_ERR_INVAL;
	lc = device_lc(pdev);
	if (IS_ERR(lc))
		return PTR_ERR(lc);

	dev_lc_remove_start(lc);
	ret = bus_host_unregister(&ctrl_pool, pdev, BUS_TYPE_USB, vfs_usb_ctrl_hal_deinit);
	if (ret != MINI_OK) {
		dev_lc_remove_finish(lc);
		return ret;
	}
	device_ops_unregister(pdev);
	dev_lc_remove_finish(lc);
	return MINI_OK;
}

/* -------------------------------------------------------------------------- */
/* 事件驱动唤醒与全双工阻塞等待辅助                                           */
/* -------------------------------------------------------------------------- */
static void vfs_usb_on_event(uint8_t rhport, enum hal_usb_class cls, uint8_t itf, uint32_t events,
			     void *ctx)
{
	MINI_UNUSED_PARAM(rhport);
	MINI_UNUSED_PARAM(cls);
	MINI_UNUSED_PARAM(itf);
#if !defined(CONFIG_OS_BARE)
	struct vfs_usb_client *cli = (struct vfs_usb_client *)ctx;
	if (!cli)
		return;

	bool in_isr = hal_is_in_isr();
	bool yield  = false;

	if ((events & (HAL_USB_EVT_RX_READY | HAL_USB_EVT_CONN_CHG)) != 0U && cli->rx_sem) {
		if (in_isr)
			MINI_IGNORE_RESULT(mini_sem_post_from_isr(cli->rx_sem, &yield));
		else
			MINI_IGNORE_RESULT(mini_sem_post(cli->rx_sem));
	}
	if ((events & (HAL_USB_EVT_TX_READY | HAL_USB_EVT_CONN_CHG)) != 0U && cli->tx_sem) {
		if (in_isr)
			MINI_IGNORE_RESULT(mini_sem_post_from_isr(cli->tx_sem, &yield));
		else
			MINI_IGNORE_RESULT(mini_sem_post(cli->tx_sem));
	}
	if (in_isr)
		mini_yield_from_isr(yield);
#else
	MINI_UNUSED_PARAM(events);
	MINI_UNUSED_PARAM(ctx);
#endif
}

static bool vfs_usb_wait_step(struct device *pdev, struct vfs_usb_client *cli, bool is_rx,
			      uint32_t start_ms, uint32_t timeout_ms)
{
	if (timeout_ms == 0U || cli->removing)
		return false;

	uint32_t wait_ms = MINI_WAIT_FOREVER;
	if (timeout_ms != MINI_WAIT_FOREVER) {
		uint32_t elapsed = mini_time_ms() - start_ms;
		if (elapsed >= timeout_ms)
			return false;
		wait_ms = timeout_ms - elapsed;
	}

#if !defined(CONFIG_OS_BARE)
	mini_sem_t *sem = is_rx ? cli->rx_sem : cli->tx_sem;
	if (!sem)
		return false;

#if !BOARD_VFS_LOCK_NONE
	/* 阻塞期间释放 pdev->lock 以允许另一方向全双工并发读写, 返回前重新加锁配平 board_device */
	bool unlocked = (pdev && pdev->lock && mini_mutex_unlock(pdev->lock) == MINI_OK);
	mt_err_t wret = mini_sem_wait(sem, wait_ms);
	if (unlocked)
		MINI_IGNORE_RESULT(mini_mutex_lock(pdev->lock, MINI_WAIT_FOREVER));
#else
	MINI_UNUSED_PARAM(pdev);
	mt_err_t wret = mini_sem_wait(sem, wait_ms);
#endif
	return (wret == MINI_OK) && !cli->removing;
#else
	MINI_UNUSED_PARAM(pdev);
	MINI_UNUSED_PARAM(is_rx);
	MINI_UNUSED_PARAM(wait_ms);
	/* 裸机单栈无抢占信号量: 推进一次非阻塞协议栈钩子 (推荐裸机调用方传 timeout_ms=0) */
	hal_usb_poll();
	if (timeout_ms != MINI_WAIT_FOREVER && (mini_time_ms() - start_ms) >= timeout_ms)
		return false;
	return !cli->removing;
#endif
}

/* -------------------------------------------------------------------------- */
/* Client VFS 操作表 (open / close / read / write / ioctl)                    */
/* -------------------------------------------------------------------------- */
static mt_err_t vfs_usb_open(struct device *pdev, uint32_t flags)
{
	struct vfs_usb_client *cli;
	struct dev_lifecycle  *lc;
	mt_err_t	       first;

	MINI_UNUSED_PARAM(flags);
	if (!pdev || !pdev->ops)
		return MINI_ERR_INVAL;

	cli = container_of(pdev->ops, struct vfs_usb_client, ops);
	lc  = device_lc(pdev);
	if (IS_ERR(lc))
		return PTR_ERR(lc);

	first = dev_lc_open_begin(lc);
	if (first < 0)
		return first;

	if (first == 1) {
		mt_err_t ret = bus_client_open_hw(&cli->base, NULL);
		if (ret != MINI_OK) {
			dev_lc_open_abort(lc);
			return ret;
		}
	}

	dev_lc_open_end(lc);
	return MINI_OK;
}

static mt_err_t vfs_usb_close(struct device *pdev)
{
	struct vfs_usb_client *cli;
	struct dev_lifecycle  *lc;
	mt_err_t	       last;

	if (!pdev || !pdev->ops)
		return MINI_ERR_INVAL;

	cli = container_of(pdev->ops, struct vfs_usb_client, ops);
	lc  = device_lc(pdev);
	if (IS_ERR(lc))
		return PTR_ERR(lc);

	last = dev_lc_close_begin(lc);
	if (last < 0)
		return last;

	if (last == 1)
		MINI_IGNORE_RESULT(bus_client_close_hw(&cli->base, NULL));

	dev_lc_close_end(lc);
	return MINI_OK;
}

static int vfs_usb_write_cdc(struct device *pdev, struct vfs_usb_client *cli, const uint8_t *buf,
			     size_t len, uint32_t timeout_ms)
{
	uint32_t start = (timeout_ms != 0U && timeout_ms != MINI_WAIT_FOREVER) ? mini_time_ms() : 0U;
	size_t	 done  = 0U;

	while (done < len) {
		int ret = hal_usb_cdc_write(cli->rhport, cli->itf, buf + done, len - done);
		if (ret < 0)
			return (done > 0U) ? (int)done : ret;
		done += (size_t)ret;
		if (done >= len)
			break;
		if (!vfs_usb_wait_step(pdev, cli, false, start, timeout_ms))
			break;
	}
	return (int)done;
}

static int vfs_usb_read_cdc(struct device *pdev, struct vfs_usb_client *cli, uint8_t *buf,
			    size_t len, uint32_t timeout_ms)
{
	uint32_t start = (timeout_ms != 0U && timeout_ms != MINI_WAIT_FOREVER) ? mini_time_ms() : 0U;

	for (;;) {
		int ret = hal_usb_cdc_read(cli->rhport, cli->itf, buf, len);
		if (ret != 0)
			return ret; /* 已读到数据 (>0) 或底层错误 (<0) 立即返回, 不强等凑满 len */
		if (!vfs_usb_wait_step(pdev, cli, true, start, timeout_ms))
			return 0;
	}
}

static int vfs_usb_write_net(struct device *pdev, struct vfs_usb_client *cli, const void *frame,
			     size_t len, uint32_t timeout_ms)
{
	uint32_t start = (timeout_ms != 0U && timeout_ms != MINI_WAIT_FOREVER) ? mini_time_ms() : 0U;

	for (;;) {
		mt_err_t ret = hal_usb_net_send(cli->rhport, cli->itf, frame, len);
		if (ret == MINI_OK)
			return (int)len;
		if (ret != MINI_ERR_AGAIN)
			return ret;
		if (!vfs_usb_wait_step(pdev, cli, false, start, timeout_ms))
			return (timeout_ms == 0U) ? MINI_ERR_AGAIN : MINI_ERR_TIMEOUT;
	}
}

static int vfs_usb_read_net(struct device *pdev, struct vfs_usb_client *cli, void *frame,
			    size_t len, uint32_t timeout_ms)
{
	uint32_t start = (timeout_ms != 0U && timeout_ms != MINI_WAIT_FOREVER) ? mini_time_ms() : 0U;

	for (;;) {
		int ret = hal_usb_net_recv(cli->rhport, cli->itf, frame, len);
		if (ret != 0)
			return ret;
		if (!vfs_usb_wait_step(pdev, cli, true, start, timeout_ms))
			return 0;
	}
}

static int vfs_usb_write_hid(struct device *pdev, struct vfs_usb_client *cli, const void *report,
			     size_t len, uint32_t timeout_ms)
{
	uint32_t start = (timeout_ms != 0U && timeout_ms != MINI_WAIT_FOREVER) ? mini_time_ms() : 0U;

	for (;;) {
		mt_err_t ret = hal_usb_hid_write_report(cli->rhport, cli->itf, cli->tx_report_id,
							report, len);
		if (ret == MINI_OK)
			return (int)len;
		if (ret != MINI_ERR_AGAIN)
			return ret;
		if (!vfs_usb_wait_step(pdev, cli, false, start, timeout_ms))
			return (timeout_ms == 0U) ? MINI_ERR_AGAIN : MINI_ERR_TIMEOUT;
	}
}

static int vfs_usb_read_hid(struct device *pdev, struct vfs_usb_client *cli, void *report,
			    size_t len, uint32_t timeout_ms)
{
	uint32_t start = (timeout_ms != 0U && timeout_ms != MINI_WAIT_FOREVER) ? mini_time_ms() : 0U;

	for (;;) {
		uint8_t rep_id = 0U;
		int	ret = hal_usb_hid_read_report(cli->rhport, cli->itf, report, len, &rep_id);
		if (ret > 0) {
			cli->last_rx_rep_id = rep_id;
			return ret;
		}
		if (ret < 0)
			return ret;
		if (!vfs_usb_wait_step(pdev, cli, true, start, timeout_ms))
			return 0;
	}
}

static int vfs_usb_write(struct device *pdev, const void *buffer, size_t len, uint32_t timeout_ms)
{
	struct vfs_usb_client *cli;
	struct dev_lifecycle  *lc;
	int		       ret;

	if (!pdev || !pdev->ops || !buffer || len == 0U)
		return MINI_ERR_INVAL;

	cli = container_of(pdev->ops, struct vfs_usb_client, ops);
	if (!cli->base.hw_open || cli->removing)
		return MINI_ERR_NODEV;

	lc = device_lc(pdev);
	if (IS_ERR(lc) || dev_lc_io_begin(lc) != MINI_OK)
		return MINI_ERR_NODEV;

#if !defined(CONFIG_OS_BARE) && !BOARD_VFS_LOCK_NONE
	if (cli->tx_lock && mini_mutex_lock(cli->tx_lock, timeout_ms) != MINI_OK) {
		dev_lc_io_end(lc);
		return MINI_ERR_BUSY;
	}
#endif

	switch (cli->cls) {
	case HAL_USB_CLASS_CDC:
		ret = vfs_usb_write_cdc(pdev, cli, (const uint8_t *)buffer, len, timeout_ms);
		break;
	case HAL_USB_CLASS_NET:
		ret = vfs_usb_write_net(pdev, cli, buffer, len, timeout_ms);
		break;
	case HAL_USB_CLASS_HID:
		ret = vfs_usb_write_hid(pdev, cli, buffer, len, timeout_ms);
		break;
	default:
		ret = MINI_ERR_INVAL;
		break;
	}

#if !defined(CONFIG_OS_BARE) && !BOARD_VFS_LOCK_NONE
	if (cli->tx_lock)
		MINI_IGNORE_RESULT(mini_mutex_unlock(cli->tx_lock));
#endif
	dev_lc_io_end(lc);
	return ret;
}

static int vfs_usb_read(struct device *pdev, void *buffer, size_t len, uint32_t timeout_ms)
{
	struct vfs_usb_client *cli;
	struct dev_lifecycle  *lc;
	int		       ret;

	if (!pdev || !pdev->ops || !buffer || len == 0U)
		return MINI_ERR_INVAL;

	cli = container_of(pdev->ops, struct vfs_usb_client, ops);
	if (!cli->base.hw_open || cli->removing)
		return MINI_ERR_NODEV;

	lc = device_lc(pdev);
	if (IS_ERR(lc) || dev_lc_io_begin(lc) != MINI_OK)
		return MINI_ERR_NODEV;

#if !defined(CONFIG_OS_BARE) && !BOARD_VFS_LOCK_NONE
	if (cli->rx_lock && mini_mutex_lock(cli->rx_lock, timeout_ms) != MINI_OK) {
		dev_lc_io_end(lc);
		return MINI_ERR_BUSY;
	}
#endif

	switch (cli->cls) {
	case HAL_USB_CLASS_CDC:
		ret = vfs_usb_read_cdc(pdev, cli, (uint8_t *)buffer, len, timeout_ms);
		break;
	case HAL_USB_CLASS_NET:
		ret = vfs_usb_read_net(pdev, cli, buffer, len, timeout_ms);
		break;
	case HAL_USB_CLASS_HID:
		ret = vfs_usb_read_hid(pdev, cli, buffer, len, timeout_ms);
		break;
	default:
		ret = MINI_ERR_INVAL;
		break;
	}

#if !defined(CONFIG_OS_BARE) && !BOARD_VFS_LOCK_NONE
	if (cli->rx_lock)
		MINI_IGNORE_RESULT(mini_mutex_unlock(cli->rx_lock));
#endif
	dev_lc_io_end(lc);
	return ret;
}

static mt_err_t vfs_usb_ioctl(struct device *pdev, int cmd, void *arg, size_t arg_len,
			      uint32_t timeout_ms)
{
	struct vfs_usb_client *cli;

	MINI_UNUSED_PARAM(timeout_ms);
	if (!pdev || !pdev->ops || !arg)
		return MINI_ERR_INVAL;

	cli = container_of(pdev->ops, struct vfs_usb_client, ops);

	switch (cmd) {
	case USB_CMD_GET_STATUS: {
		if (arg_len < sizeof(struct vfs_usb_status))
			return MINI_ERR_INVAL;
		struct vfs_usb_status *st = (struct vfs_usb_status *)arg;
		st->rhport		  = cli->rhport;
		st->itf			  = cli->itf;
		st->mounted		  = hal_usb_is_ready(cli->rhport) ? 1U : 0U;
		if (cli->cls == HAL_USB_CLASS_CDC)
			st->connected = hal_usb_cdc_is_connected(cli->rhport, cli->itf) ? 1U : 0U;
		else if (cli->cls == HAL_USB_CLASS_NET)
			st->connected = hal_usb_net_is_link_up(cli->rhport, cli->itf) ? 1U : 0U;
		else if (cli->cls == HAL_USB_CLASS_HID)
			st->connected = hal_usb_hid_is_ready(cli->rhport, cli->itf) ? 1U : 0U;
		else
			st->connected = 0U;
		return MINI_OK;
	}
	case USB_CMD_GET_MAC:
		if (cli->cls != HAL_USB_CLASS_NET || arg_len < HAL_USB_MAC_LEN)
			return MINI_ERR_INVAL;
		return hal_usb_net_get_mac(cli->rhport, cli->itf, (uint8_t *)arg);
	case USB_CMD_GET_MTU:
		if (cli->cls != HAL_USB_CLASS_NET || arg_len < sizeof(uint16_t))
			return MINI_ERR_INVAL;
		*(uint16_t *)arg = cli->net_mtu ? cli->net_mtu
						: hal_usb_net_get_mtu(cli->rhport, cli->itf);
		return MINI_OK;
	case USB_CMD_SET_REPORT_ID:
		if (cli->cls != HAL_USB_CLASS_HID || arg_len < sizeof(uint8_t))
			return MINI_ERR_INVAL;
		cli->tx_report_id = *(const uint8_t *)arg;
		return MINI_OK;
	case USB_CMD_GET_REPORT_ID:
		if (cli->cls != HAL_USB_CLASS_HID || arg_len < sizeof(uint8_t))
			return MINI_ERR_INVAL;
		*(uint8_t *)arg = cli->last_rx_rep_id ? cli->last_rx_rep_id : cli->tx_report_id;
		return MINI_OK;
	default:
		return MINI_ERR_NOTSUPP;
	}
}

static const struct file_operations usb_client_fops = {
	.open  = vfs_usb_open,
	.close = vfs_usb_close,
	.write = vfs_usb_write,
	.read  = vfs_usb_read,
	.ioctl = vfs_usb_ioctl,
};

/* -------------------------------------------------------------------------- */
/* Client probe / remove                                                      */
/* -------------------------------------------------------------------------- */
static uint8_t vfs_usb_parse_itf(const struct device *pdev)
{
	int itf = 0;

	if (device_get_prop_int(pdev, "itf", &itf) == MINI_OK && itf >= 0)
		return (uint8_t)itf;
	if (pdev->node && pdev->node->reg_count > 0 && pdev->node->regs &&
	    pdev->node->regs[0].addr) {
		return (uint8_t)pdev->node->regs[0].addr[0];
	}
	return 0U;
}

static mt_err_t vfs_usb_client_probe_cls(struct device *pdev, enum hal_usb_class cls)
{
	struct vfs_usb_client *cli = NULL;
	struct vfs_usb_ctrl   *ctrl;
	uint8_t		       itf;
	mt_err_t	       ret;

	if (!pdev)
		return MINI_ERR_INVAL;

	itf = vfs_usb_parse_itf(pdev);
	if (itf >= HAL_USB_MAX_ITF_PER_CLASS)
		return MINI_ERR_INVAL;

	MINI_IGNORE_RESULT(MINI_TREE_DEVICE_MAGIC_CREATE(usb, pdev));

	ret = bus_client_register(&client_pool, pdev, BUS_TYPE_USB,
				  (struct bus_client_desc **)&cli);
	if (ret != MINI_OK)
		return ret;

	ctrl	      = (struct vfs_usb_ctrl *)cli->base.host;
	cli->cls      = cls;
	cli->rhport   = ctrl->usb.cfg.rhport;
	cli->itf      = itf;
	cli->removing = 0U;
	cli->ops      = usb_client_fops;

	if (cls == HAL_USB_CLASS_HID) {
		int rep_id = 0;
		if (device_get_prop_int(pdev, "report-id", &rep_id) == MINI_OK && rep_id >= 0 &&
		    rep_id <= 255)
			cli->tx_report_id = (uint8_t)rep_id;
	} else if (cls == HAL_USB_CLASS_NET) {
		int mtu_val = (int)hal_usb_net_get_mtu(cli->rhport, cli->itf);
		MINI_IGNORE_RESULT(device_get_prop_int(pdev, "mtu", &mtu_val));
		if (mtu_val <= 64 || mtu_val > 2048) {
			ret = MINI_ERR_INVAL;
			goto err_unreg;
		}
		cli->net_mtu = (uint16_t)mtu_val;

		int mac_elems[HAL_USB_MAC_LEN];
		if (device_get_prop_int_array(pdev, "mac-addr", mac_elems, (int)HAL_USB_MAC_LEN) ==
		    (int)HAL_USB_MAC_LEN) {
			uint8_t mac[HAL_USB_MAC_LEN];
			for (size_t i = 0U; i < HAL_USB_MAC_LEN; i++)
				mac[i] = (uint8_t)mac_elems[i];
			MINI_IGNORE_RESULT(hal_usb_net_set_mac(cli->rhport, cli->itf, mac));
		}
	}

#if !defined(CONFIG_OS_BARE)
	if (mini_sem_create_binary_static(&cli->rx_sem, cli->rx_sem_buf, sizeof(cli->rx_sem_buf)) !=
		    MINI_OK ||
	    mini_sem_create_binary_static(&cli->tx_sem, cli->tx_sem_buf, sizeof(cli->tx_sem_buf)) !=
		    MINI_OK) {
		ret = MINI_ERR_NOMEM;
		goto err_sync;
	}
#if !BOARD_VFS_LOCK_NONE
	if (mini_mutex_create_static(&cli->rx_lock, cli->rx_lock_buf, sizeof(cli->rx_lock_buf)) !=
		    MINI_OK ||
	    mini_mutex_create_static(&cli->tx_lock, cli->tx_lock_buf, sizeof(cli->tx_lock_buf)) !=
		    MINI_OK) {
		ret = MINI_ERR_NOMEM;
		goto err_sync;
	}
#endif
#endif

	ret = hal_usb_register_event_cb(cli->rhport, cli->cls, cli->itf, vfs_usb_on_event, cli);
	if (ret != MINI_OK)
		goto err_sync;

	pdev->ops = &cli->ops;
	if (device_set_priv(pdev, cli) != MINI_OK) {
		MINI_IGNORE_RESULT(
			hal_usb_register_event_cb(cli->rhport, cli->cls, cli->itf, NULL, NULL));
		pdev->ops = NULL;
		ret	  = MINI_ERR_IO;
		goto err_sync;
	}

	MT_LOG_INFO(client_tag, "probe OK: %s cls=%d rhport=%u itf=%u", device_get_name(pdev),
		    (int)cls, (unsigned)cli->rhport, (unsigned)cli->itf);
	return MINI_OK;

err_sync:
#if !defined(CONFIG_OS_BARE)
#if !BOARD_VFS_LOCK_NONE
	if (cli->tx_lock)
		mini_mutex_destroy(cli->tx_lock);
	if (cli->rx_lock)
		mini_mutex_destroy(cli->rx_lock);
#endif
	if (cli->tx_sem)
		mini_sem_destroy(cli->tx_sem);
	if (cli->rx_sem)
		mini_sem_destroy(cli->rx_sem);
#endif
err_unreg:
	bus_client_unregister(&client_pool, &cli->base, NULL);
	return ret;
}

MINI_WEAK mt_err_t vfs_usb_client_remove(struct device *pdev)
{
	struct vfs_usb_client *cli;
	struct dev_lifecycle  *lc;

	if (!pdev || !pdev->ops)
		return MINI_ERR_INVAL;

	cli = container_of(pdev->ops, struct vfs_usb_client, ops);
	lc  = device_lc(pdev);
	if (IS_ERR(lc))
		return PTR_ERR(lc);

	cli->removing = 1U;
	dev_lc_remove_start(lc);
#if !defined(CONFIG_OS_BARE)
	if (cli->rx_sem)
		MINI_IGNORE_RESULT(mini_sem_post(cli->rx_sem));
	if (cli->tx_sem)
		MINI_IGNORE_RESULT(mini_sem_post(cli->tx_sem));
#endif
	device_ops_unregister(pdev);
	if (dev_lc_remove_drain(lc, MINI_WAIT_FOREVER) != MINI_OK) {
		dev_lc_remove_finish(lc);
		return MINI_ERR_IO;
	}

	MINI_IGNORE_RESULT(hal_usb_register_event_cb(cli->rhport, cli->cls, cli->itf, NULL, NULL));
#if !defined(CONFIG_OS_BARE)
#if !BOARD_VFS_LOCK_NONE
	if (cli->tx_lock)
		mini_mutex_destroy(cli->tx_lock);
	if (cli->rx_lock)
		mini_mutex_destroy(cli->rx_lock);
#endif
	if (cli->tx_sem)
		mini_sem_destroy(cli->tx_sem);
	if (cli->rx_sem)
		mini_sem_destroy(cli->rx_sem);
#endif
	bus_client_unregister(&client_pool, &cli->base, NULL);
	dev_lc_remove_finish(lc);
	return MINI_OK;
}

MINI_WEAK mt_err_t vfs_usb_cdc_probe(struct device *pdev)
{
	return vfs_usb_client_probe_cls(pdev, HAL_USB_CLASS_CDC);
}

MINI_WEAK mt_err_t vfs_usb_ecm_probe(struct device *pdev)
{
	return vfs_usb_client_probe_cls(pdev, HAL_USB_CLASS_NET);
}

MINI_WEAK mt_err_t vfs_usb_hid_probe(struct device *pdev)
{
	return vfs_usb_client_probe_cls(pdev, HAL_USB_CLASS_HID);
}

DRIVER_REGISTER_WEAK(vfs_usb_ctrl, "mt-usb", vfs_usb_ctrl_probe, vfs_usb_ctrl_remove)
DRIVER_REGISTER_WEAK(vfs_usb_cdc_acm, "mt-usb-cdc-acm", vfs_usb_cdc_probe, vfs_usb_client_remove)
DRIVER_REGISTER_WEAK(vfs_usb_cdc_ecm, "mt-usb-cdc-ecm", vfs_usb_ecm_probe, vfs_usb_client_remove)
DRIVER_REGISTER_WEAK(vfs_usb_hid, "mt-usb-hid", vfs_usb_hid_probe, vfs_usb_client_remove)
