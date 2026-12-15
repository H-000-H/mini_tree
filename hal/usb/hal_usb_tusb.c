/**
 * @file hal_usb_tusb.c
 * @author H-000-H
 * @brief 内置 TinyUSB Device 协议栈后端 — 统一实现 hal_usb 协议栈与 CDC / NET / HID 非阻塞数据面
 * @note  关键机制:
 *        1. 单一推进者: RTOS 下由唯一高优守护线程 usb_daemon 阻塞于信号量推进 tud_task_ext(0, false)
 *           与网络 TX 排空, 裸机下由 hal_usb_poll() (mini_tree_system_loop) 非重入推进;
 *           读写数据面绝不重入 tud_task()!
 *        2. 零忙等事件通知: TinyUSB 回调触发 HAL_USB_EVT_RX_READY / TX_READY / CONN_CHG, 唤醒 VFS 信号量。
 *        3. 网卡完整闭环: SPSC 收发帧缓冲 + 收包自动 tud_network_recv_renew() + 双端 MAC 防冲突自动派生。
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "hal_usb.h"

#include "buffer.h"
#include "compiler_compat.h"
#include "config.h"
#include "mini_backend.h"
#include "mini_critical.h"
#include "mini_time.h"
#include "status.h"
#include "system_log.h"
#include "tusb.h"
#include <string.h>

#if defined(CONFIG_USB) && defined(CONFIG_USB_TINYUSB)

static const char *const tag = "hal_usb_tusb";

/* -------------------------------------------------------------------------- */
/* 事件回调注册表 (O(1) 按 [rhport][cls][itf] 直接索引)                        */
/* -------------------------------------------------------------------------- */
struct tusb_cb_entry {
	hal_usb_event_cb_t cb;
	void		  *ctx;
};

static struct tusb_cb_entry cb_table[HAL_USB_MAX_RHPORTS][HAL_USB_CLASS_COUNT]
				    [HAL_USB_MAX_ITF_PER_CLASS];
static uint8_t		    active_rhport;
static uint8_t		    stack_ref_count;

static void tusb_emit_event(uint8_t rhport, enum hal_usb_class cls, uint8_t itf, uint32_t events)
{
	if (rhport >= HAL_USB_MAX_RHPORTS || cls >= HAL_USB_CLASS_COUNT ||
	    itf >= HAL_USB_MAX_ITF_PER_CLASS)
		return;

	hal_usb_event_cb_t cb  = cb_table[rhport][cls][itf].cb;
	void		  *ctx = cb_table[rhport][cls][itf].ctx;
	if (cb)
		cb(rhport, cls, itf, events, ctx);
}

static void tusb_emit_all_conn_chg(uint8_t rhport)
{
	for (uint8_t c = 0U; c < (uint8_t)HAL_USB_CLASS_COUNT; c++) {
		for (uint8_t i = 0U; i < HAL_USB_MAX_ITF_PER_CLASS; i++) {
			tusb_emit_event(rhport, (enum hal_usb_class)c, i,
					HAL_USB_EVT_CONN_CHG | HAL_USB_EVT_RX_READY |
						HAL_USB_EVT_TX_READY);
		}
	}
}

/* -------------------------------------------------------------------------- */
/* 网络 Class (ECM / RNDIS / NCM) SPSC 收发帧缓冲                              */
/* -------------------------------------------------------------------------- */
#if CFG_TUD_ECM_RNDIS || CFG_TUD_NCM

#ifndef CONFIG_USB_NET_DEPTH
#define CONFIG_USB_NET_DEPTH 2U
#endif
#define TUSB_NET_Q_DEPTH CONFIG_USB_NET_DEPTH

_Static_assert((TUSB_NET_Q_DEPTH & (TUSB_NET_Q_DEPTH - 1U)) == 0U,
	       "CONFIG_USB_NET_DEPTH must be a power of 2");
_Static_assert(CFG_TUD_NET_MTU < UINT16_MAX, "CFG_TUD_NET_MTU must fit in uint16_t");

struct tusb_net_frame {
	uint8_t	 data[CFG_TUD_NET_MTU];
	uint16_t len;
};

static struct fifo_uni_spsc net_rx_fifo;
static uint8_t net_rx_ring[TUSB_NET_Q_DEPTH * sizeof(struct tusb_net_frame)] MINI_ALIGNED(4);

static struct fifo_uni_spsc net_tx_fifo;
static uint8_t net_tx_ring[TUSB_NET_Q_DEPTH * sizeof(struct tusb_net_frame)] MINI_ALIGNED(4);

static volatile uint8_t net_fifos_inited;
static volatile uint8_t net_rx_stalled;

/* 设备侧 lwIP MAC 与汇报给 PC 主机侧虚拟网卡的 Peer MAC (末字节翻转防二层冲突) */
static uint8_t net_dev_mac[HAL_USB_MAC_LEN] = {
#ifdef CONFIG_USB_NET_MAC0
	CONFIG_USB_NET_MAC0, CONFIG_USB_NET_MAC1, CONFIG_USB_NET_MAC2,
	CONFIG_USB_NET_MAC3, CONFIG_USB_NET_MAC4, CONFIG_USB_NET_MAC5
#else
	0x02U, 0x00U, 0x00U, 0x00U, 0x00U, 0x01U
#endif
};

uint8_t tud_network_mac_address[HAL_USB_MAC_LEN] = {
#ifdef CONFIG_USB_NET_MAC0
	(uint8_t)((CONFIG_USB_NET_MAC0 & 0xFEU) | 0x02U),
	CONFIG_USB_NET_MAC1,
	CONFIG_USB_NET_MAC2,
	CONFIG_USB_NET_MAC3,
	CONFIG_USB_NET_MAC4,
	(uint8_t)(CONFIG_USB_NET_MAC5 ^ 0x01U)
#else
	0x02U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U
#endif
};

static void tusb_net_fifos_ensure_init(void)
{
	if (!net_fifos_inited) {
		MINI_IGNORE_RESULT(fifo_uni_init(&net_rx_fifo, net_rx_ring,
						 (uint16_t)sizeof(struct tusb_net_frame),
						 TUSB_NET_Q_DEPTH));
		MINI_IGNORE_RESULT(fifo_uni_init(&net_tx_fifo, net_tx_ring,
						 (uint16_t)sizeof(struct tusb_net_frame),
						 TUSB_NET_Q_DEPTH));
		net_rx_stalled	 = 0U;
		net_fifos_inited = 1U;
	}
}

static bool tusb_net_can_drain(void)
{
	if (!net_fifos_inited || !tud_ready())
		return false;
	void *slot_raw = NULL;
	if (fifo_uni_read_peek(&net_tx_fifo, &slot_raw) != BUFF_OK || !slot_raw)
		return false;
	const struct tusb_net_frame *slot = (const struct tusb_net_frame *)slot_raw;
	return tud_network_can_xmit(slot->len);
}

static void tusb_net_drain_tx(void)
{
	if (!net_fifos_inited || !tud_ready())
		return;

	if (net_rx_stalled) {
		void *dummy = NULL;
		if (fifo_uni_write_acquire(&net_rx_fifo, &dummy) == BUFF_OK) {
			net_rx_stalled = 0U;
			tud_network_recv_renew();
		}
	}

	bool sent_any = false;
	for (;;) {
		void *slot_raw = NULL;
		if (fifo_uni_read_peek(&net_tx_fifo, &slot_raw) != BUFF_OK || !slot_raw)
			break;
		struct tusb_net_frame *slot = (struct tusb_net_frame *)slot_raw;
		if (!tud_network_can_xmit(slot->len))
			break;

		/* tud_network_xmit 内部同步调用 tud_network_xmit_cb 完成数据拷入端点缓冲 */
		tud_network_xmit(slot->data, slot->len);
		MINI_IGNORE_RESULT(fifo_uni_read_release(&net_tx_fifo));
		sent_any = true;
	}

	if (sent_any)
		tusb_emit_event(active_rhport, HAL_USB_CLASS_NET, 0U, HAL_USB_EVT_TX_READY);
}

void tud_network_init_cb(void)
{
	net_fifos_inited = 0U;
	tusb_net_fifos_ensure_init();
	tusb_emit_event(active_rhport, HAL_USB_CLASS_NET, 0U,
			HAL_USB_EVT_CONN_CHG | HAL_USB_EVT_TX_READY);
}

bool tud_network_recv_cb(const uint8_t *src, uint16_t size)
{
	if (!src || size == 0U || size > (uint16_t)CFG_TUD_NET_MTU)
		return false;

	tusb_net_fifos_ensure_init();
	void *slot_raw = NULL;
	if (fifo_uni_write_acquire(&net_rx_fifo, &slot_raw) != BUFF_OK || !slot_raw) {
		net_rx_stalled = 1U;
		return false;
	}

	struct tusb_net_frame *slot = (struct tusb_net_frame *)slot_raw;
	MINI_IGNORE_RESULT(mini_mem_copy(slot->data, src, size));
	slot->len = size;
	MINI_IGNORE_RESULT(fifo_uni_write_commit(&net_rx_fifo));

	/* 帧已安全拷入队列, 立即重新武装 OUT 端点以继续收下一帧 */
	tud_network_recv_renew();
	tusb_emit_event(active_rhport, HAL_USB_CLASS_NET, 0U, HAL_USB_EVT_RX_READY);
	return true;
}

uint16_t tud_network_xmit_cb(uint8_t *dst, void *ref, uint16_t arg)
{
	if (!dst || !ref || arg == 0U)
		return 0U;
	MINI_IGNORE_RESULT(mini_mem_copy(dst, ref, arg));
	return arg;
}

#else /* !(CFG_TUD_ECM_RNDIS || CFG_TUD_NCM) */
static bool tusb_net_can_drain(void)
{
	return false;
}
static void tusb_net_drain_tx(void)
{
}
#endif

/* -------------------------------------------------------------------------- */
/* HID 双向 Report 缓冲与回调                                                  */
/* -------------------------------------------------------------------------- */
#if CFG_TUD_HID

#define TUSB_HID_RX_DEPTH 2U

struct tusb_hid_rx_pkt {
	uint8_t data[HAL_USB_HID_MAX_REPORT];
	uint8_t len;
	uint8_t report_id;
};

static struct fifo_uni_spsc hid_rx_fifo[CFG_TUD_HID];
static uint8_t hid_rx_ring[CFG_TUD_HID][TUSB_HID_RX_DEPTH * sizeof(struct tusb_hid_rx_pkt)]
	MINI_ALIGNED(4);
static uint8_t hid_fifos_inited;

static void tusb_hid_fifos_ensure_init(void)
{
	if (!hid_fifos_inited) {
		for (uint8_t i = 0U; i < (uint8_t)CFG_TUD_HID; i++) {
			MINI_IGNORE_RESULT(fifo_uni_init(&hid_rx_fifo[i], hid_rx_ring[i],
							 (uint16_t)sizeof(struct tusb_hid_rx_pkt),
							 TUSB_HID_RX_DEPTH));
		}
		hid_fifos_inited = 1U;
	}
}

MINI_WEAK uint16_t tud_hid_get_report_cb(uint8_t instance, uint8_t report_id,
					 hid_report_type_t report_type, uint8_t *buffer,
					 uint16_t reqlen)
{
	MINI_UNUSED_PARAM(instance);
	MINI_UNUSED_PARAM(report_id);
	MINI_UNUSED_PARAM(report_type);
	MINI_UNUSED_PARAM(buffer);
	MINI_UNUSED_PARAM(reqlen);
	return 0U;
}

MINI_WEAK void tud_hid_set_report_cb(uint8_t instance, uint8_t report_id,
				     hid_report_type_t report_type, const uint8_t *buffer,
				     uint16_t bufsize)
{
	MINI_UNUSED_PARAM(report_type);
	if (instance >= (uint8_t)CFG_TUD_HID || !buffer || bufsize == 0U)
		return;

	tusb_hid_fifos_ensure_init();
	void *slot_raw = NULL;
	if (fifo_uni_write_acquire(&hid_rx_fifo[instance], &slot_raw) != BUFF_OK || !slot_raw)
		return;

	struct tusb_hid_rx_pkt *pkt  = (struct tusb_hid_rx_pkt *)slot_raw;
	uint16_t		copy = (bufsize > HAL_USB_HID_MAX_REPORT)
					       ? (uint16_t)HAL_USB_HID_MAX_REPORT
					       : bufsize;
	MINI_IGNORE_RESULT(mini_mem_copy(pkt->data, buffer, copy));
	pkt->len       = (uint8_t)copy;
	pkt->report_id = report_id;
	MINI_IGNORE_RESULT(fifo_uni_write_commit(&hid_rx_fifo[instance]));

	tusb_emit_event(active_rhport, HAL_USB_CLASS_HID, instance, HAL_USB_EVT_RX_READY);
}

void tud_hid_report_complete_cb(uint8_t instance, const uint8_t *report, uint16_t len)
{
	MINI_UNUSED_PARAM(report);
	MINI_UNUSED_PARAM(len);
	tusb_emit_event(active_rhport, HAL_USB_CLASS_HID, instance, HAL_USB_EVT_TX_READY);
}

#endif /* CFG_TUD_HID */

/* -------------------------------------------------------------------------- */
/* CDC 回调与设备级连接回调                                                    */
/* -------------------------------------------------------------------------- */
#if CFG_TUD_CDC
void tud_cdc_rx_cb(uint8_t itf)
{
	tusb_emit_event(active_rhport, HAL_USB_CLASS_CDC, itf, HAL_USB_EVT_RX_READY);
}

void tud_cdc_tx_complete_cb(uint8_t itf)
{
	tusb_emit_event(active_rhport, HAL_USB_CLASS_CDC, itf, HAL_USB_EVT_TX_READY);
}

void tud_cdc_line_state_cb(uint8_t itf, bool dtr, bool rts)
{
	MINI_UNUSED_PARAM(dtr);
	MINI_UNUSED_PARAM(rts);
	tusb_emit_event(active_rhport, HAL_USB_CLASS_CDC, itf,
			HAL_USB_EVT_CONN_CHG | HAL_USB_EVT_RX_READY | HAL_USB_EVT_TX_READY);
}
#endif /* CFG_TUD_CDC */

MINI_WEAK void tud_mount_cb(void)
{
	tusb_emit_all_conn_chg(active_rhport);
}

MINI_WEAK void tud_umount_cb(void)
{
	tusb_emit_all_conn_chg(active_rhport);
}

MINI_WEAK void tud_suspend_cb(bool remote_wakeup_en)
{
	MINI_UNUSED_PARAM(remote_wakeup_en);
	tusb_emit_all_conn_chg(active_rhport);
}

MINI_WEAK void tud_resume_cb(void)
{
	tusb_emit_all_conn_chg(active_rhport);
}

/* -------------------------------------------------------------------------- */
/* OS 守护线程 / 裸机轮询推进器                                                */
/* -------------------------------------------------------------------------- */
#if defined(CONFIG_OS_BARE)

uint32_t tusb_time_millis_api(void)
{
	return mini_time_ms();
}

static volatile uint8_t bare_poll_busy;

void hal_usb_poll(void)
{
	if (!tud_inited() || bare_poll_busy)
		return;
	bare_poll_busy = 1U;
	MINI_IGNORE_RESULT(tud_task_ext(0U, false));
	tusb_net_drain_tx();
	bare_poll_busy = 0U;
}

#else /* !CONFIG_OS_BARE */

#ifndef CONFIG_USB_DAEMON_STACK_SIZE
#define CONFIG_USB_DAEMON_STACK_SIZE 2048U
#endif

#ifndef CONFIG_USB_DAEMON_PRIO
#if defined(CONFIG_OS_FREERTOS)
#define CONFIG_USB_DAEMON_PRIO 26U
#else
#define CONFIG_USB_DAEMON_PRIO 2U
#endif
#endif

static uint8_t		  usb_daemon_sem_buf[MINI_SEM_STORAGE_SIZE] MINI_ALIGNED(4);
static mini_sem_t	 *usb_daemon_sem;
static mini_task_handle_t usb_daemon_task;

void hal_usb_tusb_wake_daemon(bool in_isr, bool *yield_pending)
{
	if (!usb_daemon_sem)
		return;
	if (in_isr) {
		bool y = false;
		MINI_IGNORE_RESULT(mini_sem_post_from_isr(usb_daemon_sem, &y));
		if (yield_pending) {
			if (y)
				*yield_pending = true;
		} else {
			mini_yield_from_isr(y);
		}
	} else {
		MINI_IGNORE_RESULT(mini_sem_post(usb_daemon_sem));
	}
}

static void usb_daemon_entry(void *param)
{
	MINI_UNUSED_PARAM(param);
	for (;;) {
		if (tud_inited()) {
			MINI_IGNORE_RESULT(tud_task_ext(0U, false));
			tusb_net_drain_tx();
		}
		if (!tud_inited() || (!tud_task_event_ready() && !tusb_net_can_drain()))
			MINI_IGNORE_RESULT(mini_sem_wait(usb_daemon_sem, MINI_WAIT_FOREVER));
	}
}

static mt_err_t tusb_daemon_ensure_started(void)
{
	if (!usb_daemon_sem) {
		mt_err_t ret = mini_sem_create_binary_static(
			&usb_daemon_sem, usb_daemon_sem_buf, sizeof(usb_daemon_sem_buf));
		if (ret != MINI_OK)
			return ret;
	}
	if (!usb_daemon_task) {
		mt_err_t ret = mini_task_create_handle(
			"usb_daemon", (uint32_t)CONFIG_USB_DAEMON_STACK_SIZE,
			(uint32_t)CONFIG_USB_DAEMON_PRIO, usb_daemon_entry, NULL, -1,
			&usb_daemon_task);
		if (ret != MINI_OK)
			return ret;
	}
	return MINI_OK;
}

void hal_usb_poll(void)
{
	/* RTOS 下由专职 usb_daemon 线程推进, 此处严禁跨线程调用 tud_task */
}

#endif /* !CONFIG_OS_BARE */

/* -------------------------------------------------------------------------- */
/* HAL USB 公共协议栈与数据面实现                                              */
/* -------------------------------------------------------------------------- */
mt_err_t hal_usb_stack_init(struct hal_usb_dev *dev)
{
	if (!dev || dev->cfg.rhport >= HAL_USB_MAX_RHPORTS)
		return MINI_ERR_INVAL;

#if CFG_TUD_ECM_RNDIS || CFG_TUD_NCM
	tusb_net_fifos_ensure_init();
#endif
#if CFG_TUD_HID
	tusb_hid_fifos_ensure_init();
#endif

#if !defined(CONFIG_OS_BARE)
	mt_err_t d_ret = tusb_daemon_ensure_started();
	if (d_ret != MINI_OK) {
		MT_LOG_ERROR(tag, "failed to start usb_daemon: %d", (int)d_ret);
		return d_ret;
	}
#endif

	tusb_rhport_init_t rh_init = {
		.role  = TUSB_ROLE_DEVICE,
		.speed = dev->cfg.high_speed ? TUSB_SPEED_HIGH : TUSB_SPEED_FULL,
	};
	active_rhport = dev->cfg.rhport;
	if (!tud_rhport_init(dev->cfg.rhport, &rh_init))
		return MINI_ERR_IO;

	dev->stack_up = 1U;
	stack_ref_count++;
#if !defined(CONFIG_OS_BARE)
	hal_usb_tusb_wake_daemon(false, NULL);
#endif
	return MINI_OK;
}

mt_err_t hal_usb_stack_deinit(struct hal_usb_dev *dev)
{
	if (!dev)
		return MINI_ERR_INVAL;
	if (dev->stack_up) {
		MINI_IGNORE_RESULT(tud_deinit(dev->cfg.rhport));
		dev->stack_up = 0U;
		if (stack_ref_count > 0U)
			stack_ref_count--;
	}
	return MINI_OK;
}

void hal_usb_irq_handler(uint8_t rhport)
{
	tud_int_handler(rhport);
}

bool hal_usb_is_ready(uint8_t rhport)
{
	MINI_UNUSED_PARAM(rhport);
	return tud_inited() && tud_ready();
}

mt_err_t hal_usb_register_event_cb(uint8_t rhport, enum hal_usb_class cls, uint8_t itf,
				   hal_usb_event_cb_t cb, void *ctx)
{
	if (rhport >= HAL_USB_MAX_RHPORTS || cls >= HAL_USB_CLASS_COUNT ||
	    itf >= HAL_USB_MAX_ITF_PER_CLASS)
		return MINI_ERR_INVAL;

	mini_irq_state_t st		  = mini_critical_enter();
	cb_table[rhport][cls][itf].cb	  = cb;
	cb_table[rhport][cls][itf].ctx	  = ctx;
	mini_critical_exit(st);
	return MINI_OK;
}

/* ---- CDC ---- */
bool hal_usb_cdc_is_connected(uint8_t rhport, uint8_t itf)
{
	MINI_UNUSED_PARAM(rhport);
#if CFG_TUD_CDC
	return (itf < (uint8_t)CFG_TUD_CDC) && tud_inited() && tud_cdc_n_ready(itf);
#else
	MINI_UNUSED_PARAM(itf);
	return false;
#endif
}

size_t hal_usb_cdc_write_avail(uint8_t rhport, uint8_t itf)
{
	MINI_UNUSED_PARAM(rhport);
#if CFG_TUD_CDC
	if (itf >= (uint8_t)CFG_TUD_CDC || !tud_inited() || !tud_cdc_n_ready(itf))
		return 0U;
	return (size_t)tud_cdc_n_write_available(itf);
#else
	MINI_UNUSED_PARAM(itf);
	return 0U;
#endif
}

int hal_usb_cdc_write(uint8_t rhport, uint8_t itf, const void *buf, size_t len)
{
	MINI_UNUSED_PARAM(rhport);
#if CFG_TUD_CDC
	if (itf >= (uint8_t)CFG_TUD_CDC || !buf)
		return MINI_ERR_INVAL;
	if (!tud_inited() || !tud_cdc_n_ready(itf))
		return MINI_ERR_NODEV;
	if (len == 0U)
		return 0;

	uint32_t written = tud_cdc_n_write(itf, buf, (uint32_t)len);
	MINI_IGNORE_RESULT(tud_cdc_n_write_flush(itf));
	return (int)written;
#else
	MINI_UNUSED_PARAM(itf);
	MINI_UNUSED_PARAM(buf);
	MINI_UNUSED_PARAM(len);
	return MINI_ERR_NOTSUPP;
#endif
}

size_t hal_usb_cdc_read_avail(uint8_t rhport, uint8_t itf)
{
	MINI_UNUSED_PARAM(rhport);
#if CFG_TUD_CDC
	if (itf >= (uint8_t)CFG_TUD_CDC || !tud_inited())
		return 0U;
	return (size_t)tud_cdc_n_available(itf);
#else
	MINI_UNUSED_PARAM(itf);
	return 0U;
#endif
}

int hal_usb_cdc_read(uint8_t rhport, uint8_t itf, void *buf, size_t len)
{
	MINI_UNUSED_PARAM(rhport);
#if CFG_TUD_CDC
	if (itf >= (uint8_t)CFG_TUD_CDC || !buf)
		return MINI_ERR_INVAL;
	if (!tud_inited())
		return MINI_ERR_NODEV;
	if (len == 0U || tud_cdc_n_available(itf) == 0U)
		return 0;

	return (int)tud_cdc_n_read(itf, buf, (uint32_t)len);
#else
	MINI_UNUSED_PARAM(itf);
	MINI_UNUSED_PARAM(buf);
	MINI_UNUSED_PARAM(len);
	return MINI_ERR_NOTSUPP;
#endif
}

/* ---- NET ---- */
mt_err_t hal_usb_net_set_mac(uint8_t rhport, uint8_t itf, const uint8_t dev_mac[HAL_USB_MAC_LEN])
{
	MINI_UNUSED_PARAM(rhport);
#if CFG_TUD_ECM_RNDIS || CFG_TUD_NCM
	if (itf != 0U || !dev_mac)
		return MINI_ERR_INVAL;
	MINI_IGNORE_RESULT(mini_mem_copy(net_dev_mac, dev_mac, HAL_USB_MAC_LEN));
	net_dev_mac[0] = (uint8_t)((net_dev_mac[0] & 0xFEU) | 0x02U);

	/* PC 主机虚拟网卡使用与设备侧不冲突的对端本地管理单播 MAC */
	MINI_IGNORE_RESULT(mini_mem_copy(tud_network_mac_address, net_dev_mac, HAL_USB_MAC_LEN));
	tud_network_mac_address[5] = (uint8_t)(net_dev_mac[5] ^ 0x01U);
	return MINI_OK;
#else
	MINI_UNUSED_PARAM(itf);
	MINI_UNUSED_PARAM(dev_mac);
	return MINI_ERR_NOTSUPP;
#endif
}

mt_err_t hal_usb_net_get_mac(uint8_t rhport, uint8_t itf, uint8_t out_mac[HAL_USB_MAC_LEN])
{
	MINI_UNUSED_PARAM(rhport);
#if CFG_TUD_ECM_RNDIS || CFG_TUD_NCM
	if (itf != 0U || !out_mac)
		return MINI_ERR_INVAL;
	MINI_IGNORE_RESULT(mini_mem_copy(out_mac, net_dev_mac, HAL_USB_MAC_LEN));
	return MINI_OK;
#else
	MINI_UNUSED_PARAM(itf);
	MINI_UNUSED_PARAM(out_mac);
	return MINI_ERR_NOTSUPP;
#endif
}

uint16_t hal_usb_net_get_mtu(uint8_t rhport, uint8_t itf)
{
	MINI_UNUSED_PARAM(rhport);
	MINI_UNUSED_PARAM(itf);
#if CFG_TUD_ECM_RNDIS || CFG_TUD_NCM
	return (uint16_t)CFG_TUD_NET_MTU;
#else
	return HAL_USB_DEFAULT_MTU;
#endif
}

bool hal_usb_net_is_link_up(uint8_t rhport, uint8_t itf)
{
	MINI_UNUSED_PARAM(rhport);
#if CFG_TUD_ECM_RNDIS || CFG_TUD_NCM
	return (itf == 0U) && tud_inited() && tud_ready();
#else
	MINI_UNUSED_PARAM(itf);
	return false;
#endif
}

mt_err_t hal_usb_net_send(uint8_t rhport, uint8_t itf, const void *frame, size_t len)
{
	MINI_UNUSED_PARAM(rhport);
#if CFG_TUD_ECM_RNDIS || CFG_TUD_NCM
	if (itf != 0U || !frame || len == 0U || len > (size_t)CFG_TUD_NET_MTU)
		return MINI_ERR_INVAL;
	if (!tud_inited() || !tud_ready())
		return MINI_ERR_NODEV;

	tusb_net_fifos_ensure_init();
	void *slot_raw = NULL;
	if (fifo_uni_write_acquire(&net_tx_fifo, &slot_raw) != BUFF_OK || !slot_raw)
		return MINI_ERR_AGAIN;

	struct tusb_net_frame *slot = (struct tusb_net_frame *)slot_raw;
	MINI_IGNORE_RESULT(mini_mem_copy(slot->data, frame, len));
	slot->len = (uint16_t)len;
	MINI_IGNORE_RESULT(fifo_uni_write_commit(&net_tx_fifo));

#if defined(CONFIG_OS_BARE)
	tusb_net_drain_tx();
#else
	hal_usb_tusb_wake_daemon(false, NULL);
#endif
	return MINI_OK;
#else
	MINI_UNUSED_PARAM(itf);
	MINI_UNUSED_PARAM(frame);
	MINI_UNUSED_PARAM(len);
	return MINI_ERR_NOTSUPP;
#endif
}

int hal_usb_net_recv(uint8_t rhport, uint8_t itf, void *frame, size_t max_len)
{
	MINI_UNUSED_PARAM(rhport);
#if CFG_TUD_ECM_RNDIS || CFG_TUD_NCM
	if (itf != 0U || !frame || max_len == 0U)
		return MINI_ERR_INVAL;
	if (!net_fifos_inited)
		return 0;

	void *slot_raw = NULL;
	if (fifo_uni_read_peek(&net_rx_fifo, &slot_raw) != BUFF_OK || !slot_raw)
		return 0;

	struct tusb_net_frame *slot	 = (struct tusb_net_frame *)slot_raw;
	uint16_t	       frame_len = slot->len;
	if ((size_t)frame_len > max_len) {
		MINI_IGNORE_RESULT(fifo_uni_read_release(&net_rx_fifo));
		return MINI_ERR_NOSPC;
	}

	MINI_IGNORE_RESULT(mini_mem_copy(frame, slot->data, frame_len));
	MINI_IGNORE_RESULT(fifo_uni_read_release(&net_rx_fifo));

	if (net_rx_stalled) {
#if defined(CONFIG_OS_BARE)
		tusb_net_drain_tx();
#else
		hal_usb_tusb_wake_daemon(false, NULL);
#endif
	}
	return (int)frame_len;
#else
	MINI_UNUSED_PARAM(itf);
	MINI_UNUSED_PARAM(frame);
	MINI_UNUSED_PARAM(max_len);
	return MINI_ERR_NOTSUPP;
#endif
}

/* ---- HID ---- */
bool hal_usb_hid_is_ready(uint8_t rhport, uint8_t itf)
{
	MINI_UNUSED_PARAM(rhport);
#if CFG_TUD_HID
	return (itf < (uint8_t)CFG_TUD_HID) && tud_inited() && tud_hid_n_ready(itf);
#else
	MINI_UNUSED_PARAM(itf);
	return false;
#endif
}

mt_err_t hal_usb_hid_write_report(uint8_t rhport, uint8_t itf, uint8_t report_id,
				  const void *report, size_t len)
{
	MINI_UNUSED_PARAM(rhport);
#if CFG_TUD_HID
	if (itf >= (uint8_t)CFG_TUD_HID || !report || len == 0U || len > HAL_USB_HID_MAX_REPORT)
		return MINI_ERR_INVAL;
	if (!tud_inited() || !tud_ready())
		return MINI_ERR_NODEV;
	if (!tud_hid_n_ready(itf))
		return MINI_ERR_AGAIN;
	return tud_hid_n_report(itf, report_id, report, (uint16_t)len) ? MINI_OK : MINI_ERR_AGAIN;
#else
	MINI_UNUSED_PARAM(itf);
	MINI_UNUSED_PARAM(report_id);
	MINI_UNUSED_PARAM(report);
	MINI_UNUSED_PARAM(len);
	return MINI_ERR_NOTSUPP;
#endif
}

int hal_usb_hid_read_report(uint8_t rhport, uint8_t itf, void *report, size_t max_len,
			    uint8_t *out_report_id)
{
	MINI_UNUSED_PARAM(rhport);
#if CFG_TUD_HID
	if (itf >= (uint8_t)CFG_TUD_HID || !report || max_len == 0U)
		return MINI_ERR_INVAL;
	if (!hid_fifos_inited)
		return 0;

	void *slot_raw = NULL;
	if (fifo_uni_read_peek(&hid_rx_fifo[itf], &slot_raw) != BUFF_OK || !slot_raw)
		return 0;

	struct tusb_hid_rx_pkt *pkt = (struct tusb_hid_rx_pkt *)slot_raw;
	if ((size_t)pkt->len > max_len) {
		MINI_IGNORE_RESULT(fifo_uni_read_release(&hid_rx_fifo[itf]));
		return MINI_ERR_NOSPC;
	}

	uint8_t len = pkt->len;
	MINI_IGNORE_RESULT(mini_mem_copy(report, pkt->data, len));
	if (out_report_id)
		*out_report_id = pkt->report_id;
	MINI_IGNORE_RESULT(fifo_uni_read_release(&hid_rx_fifo[itf]));
	return (int)len;
#else
	MINI_UNUSED_PARAM(itf);
	MINI_UNUSED_PARAM(report);
	MINI_UNUSED_PARAM(max_len);
	MINI_UNUSED_PARAM(out_report_id);
	return MINI_ERR_NOTSUPP;
#endif
}

#endif /* CONFIG_USB && CONFIG_USB_TINYUSB */
