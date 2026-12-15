/**
 * @file hal_usb_virtual.c
 * @brief Renode 测试板级虚拟 USB Device HAL 强实现 (模拟对端 PC USB 主机)
 * @note  覆盖多 CDC 串口独立回环、双向 HID Report 应答、USB 虚拟网卡 ARP 应答与二层回环,
 *        并真实触发 HAL_USB_EVT_RX_READY / TX_READY 事件回调验证 VFS 信号量阻塞同步。
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "hal_usb.h"

#include "compiler_compat.h"
#include "config.h"
#include "status.h"
#include <string.h>

#if defined(CONFIG_USB) && !defined(CONFIG_USB_TINYUSB)

struct vusb_cb {
	hal_usb_event_cb_t cb;
	void		  *ctx;
};

static struct vusb_cb g_cbs[HAL_USB_MAX_RHPORTS][HAL_USB_CLASS_COUNT][HAL_USB_MAX_ITF_PER_CLASS];
static uint8_t	      g_stack_up[HAL_USB_MAX_RHPORTS];

/* 多实例 CDC 独立缓冲 */
static uint8_t g_cdc_rx[HAL_USB_MAX_ITF_PER_CLASS][256];
static size_t  g_cdc_len[HAL_USB_MAX_ITF_PER_CLASS];

/* 多实例双向 HID 独立缓冲 */
static uint8_t g_hid_rx[HAL_USB_MAX_ITF_PER_CLASS][HAL_USB_HID_MAX_REPORT];
static uint8_t g_hid_len[HAL_USB_MAX_ITF_PER_CLASS];
static uint8_t g_hid_rep_id[HAL_USB_MAX_ITF_PER_CLASS];

/* USB 虚拟网卡 (模拟对端 PC 主机 192.168.200.1 / MAC = dev_mac ^ 0x01) */
static uint8_t	g_net_mac[HAL_USB_MAC_LEN] = { 0x02U, 0x00U, 0x00U, 0x00U, 0x00U, 0x01U };
static uint8_t	g_net_rx_frame[1536];
static uint16_t g_net_rx_len;

static void vusb_fire(uint8_t rhport, enum hal_usb_class cls, uint8_t itf, uint32_t events)
{
	if (rhport >= HAL_USB_MAX_RHPORTS || cls >= HAL_USB_CLASS_COUNT ||
	    itf >= HAL_USB_MAX_ITF_PER_CLASS)
		return;
	hal_usb_event_cb_t cb  = g_cbs[rhport][cls][itf].cb;
	void		  *ctx = g_cbs[rhport][cls][itf].ctx;
	if (cb)
		cb(rhport, cls, itf, events, ctx);
}

mt_err_t hal_usb_hw_init(struct hal_usb_dev *dev, const struct hal_usb_config *cfg)
{
	if (!dev || !cfg)
		return MINI_ERR_INVAL;
	dev->cfg       = *cfg;
	dev->hw_inited = 1U;
	return MINI_OK;
}

mt_err_t hal_usb_hw_deinit(struct hal_usb_dev *dev)
{
	if (!dev)
		return MINI_ERR_INVAL;
	dev->hw_inited = 0U;
	return MINI_OK;
}

mt_err_t hal_usb_irq_enable(const struct hal_usb_dev *dev)
{
	return dev ? MINI_OK : MINI_ERR_INVAL;
}

mt_err_t hal_usb_irq_disable(const struct hal_usb_dev *dev)
{
	return dev ? MINI_OK : MINI_ERR_INVAL;
}

mt_err_t hal_usb_stack_init(struct hal_usb_dev *dev)
{
	if (!dev || dev->cfg.rhport >= HAL_USB_MAX_RHPORTS)
		return MINI_ERR_INVAL;
	g_stack_up[dev->cfg.rhport] = 1U;
	dev->stack_up		    = 1U;
	return MINI_OK;
}

mt_err_t hal_usb_stack_deinit(struct hal_usb_dev *dev)
{
	if (!dev || dev->cfg.rhport >= HAL_USB_MAX_RHPORTS)
		return MINI_ERR_INVAL;
	g_stack_up[dev->cfg.rhport] = 0U;
	dev->stack_up		    = 0U;
	return MINI_OK;
}

void hal_usb_irq_handler(uint8_t rhport)
{
	MINI_UNUSED_PARAM(rhport);
}

void hal_usb_poll(void)
{
}

bool hal_usb_is_ready(uint8_t rhport)
{
	return (rhport < HAL_USB_MAX_RHPORTS) && (g_stack_up[rhport] != 0U);
}

mt_err_t hal_usb_register_event_cb(uint8_t rhport, enum hal_usb_class cls, uint8_t itf,
				   hal_usb_event_cb_t cb, void *ctx)
{
	if (rhport >= HAL_USB_MAX_RHPORTS || cls >= HAL_USB_CLASS_COUNT ||
	    itf >= HAL_USB_MAX_ITF_PER_CLASS)
		return MINI_ERR_INVAL;
	g_cbs[rhport][cls][itf].cb  = cb;
	g_cbs[rhport][cls][itf].ctx = ctx;
	return MINI_OK;
}

bool hal_usb_cdc_is_connected(uint8_t rhport, uint8_t itf)
{
	return hal_usb_is_ready(rhport) && (itf < HAL_USB_MAX_ITF_PER_CLASS);
}

size_t hal_usb_cdc_write_avail(uint8_t rhport, uint8_t itf)
{
	if (!hal_usb_cdc_is_connected(rhport, itf))
		return 0U;
	return sizeof(g_cdc_rx[itf]) - g_cdc_len[itf];
}

int hal_usb_cdc_write(uint8_t rhport, uint8_t itf, const void *buf, size_t len)
{
	if (!buf || itf >= HAL_USB_MAX_ITF_PER_CLASS)
		return MINI_ERR_INVAL;
	if (!hal_usb_is_ready(rhport))
		return MINI_ERR_NODEV;

	size_t space = sizeof(g_cdc_rx[itf]) - g_cdc_len[itf];
	size_t copy  = (len < space) ? len : space;
	if (copy > 0U) {
		memcpy(g_cdc_rx[itf] + g_cdc_len[itf], buf, copy);
		g_cdc_len[itf] += copy;
		vusb_fire(rhport, HAL_USB_CLASS_CDC, itf,
			  HAL_USB_EVT_TX_READY | HAL_USB_EVT_RX_READY);
	}
	return (int)copy;
}

size_t hal_usb_cdc_read_avail(uint8_t rhport, uint8_t itf)
{
	if (!hal_usb_cdc_is_connected(rhport, itf))
		return 0U;
	return g_cdc_len[itf];
}

int hal_usb_cdc_read(uint8_t rhport, uint8_t itf, void *buf, size_t len)
{
	if (!buf || itf >= HAL_USB_MAX_ITF_PER_CLASS)
		return MINI_ERR_INVAL;
	if (!hal_usb_is_ready(rhport))
		return MINI_ERR_NODEV;
	if (g_cdc_len[itf] == 0U || len == 0U)
		return 0;

	size_t copy = (len < g_cdc_len[itf]) ? len : g_cdc_len[itf];
	memcpy(buf, g_cdc_rx[itf], copy);
	size_t rem = g_cdc_len[itf] - copy;
	if (rem > 0U)
		memmove(g_cdc_rx[itf], g_cdc_rx[itf] + copy, rem);
	g_cdc_len[itf] = rem;
	return (int)copy;
}

mt_err_t hal_usb_net_set_mac(uint8_t rhport, uint8_t itf, const uint8_t dev_mac[HAL_USB_MAC_LEN])
{
	MINI_UNUSED_PARAM(rhport);
	if (itf != 0U || !dev_mac)
		return MINI_ERR_INVAL;
	memcpy(g_net_mac, dev_mac, HAL_USB_MAC_LEN);
	return MINI_OK;
}

mt_err_t hal_usb_net_get_mac(uint8_t rhport, uint8_t itf, uint8_t out_mac[HAL_USB_MAC_LEN])
{
	MINI_UNUSED_PARAM(rhport);
	if (itf != 0U || !out_mac)
		return MINI_ERR_INVAL;
	memcpy(out_mac, g_net_mac, HAL_USB_MAC_LEN);
	return MINI_OK;
}

uint16_t hal_usb_net_get_mtu(uint8_t rhport, uint8_t itf)
{
	MINI_UNUSED_PARAM(rhport);
	MINI_UNUSED_PARAM(itf);
	return HAL_USB_DEFAULT_MTU;
}

bool hal_usb_net_is_link_up(uint8_t rhport, uint8_t itf)
{
	return hal_usb_is_ready(rhport) && (itf == 0U);
}

mt_err_t hal_usb_net_send(uint8_t rhport, uint8_t itf, const void *frame, size_t len)
{
	if (itf != 0U || !frame || len < 14U || len > sizeof(g_net_rx_frame))
		return MINI_ERR_INVAL;
	if (!hal_usb_is_ready(rhport))
		return MINI_ERR_NODEV;

	const uint8_t *tx	= (const uint8_t *)frame;
	uint8_t	       peer[6];
	memcpy(peer, g_net_mac, 6U);
	peer[5] ^= 0x01U;

	/* ARP Request -> 合成对端虚拟主机 (peer MAC, IP = TPA) 的 ARP Reply */
	if (len >= 42U && tx[12] == 0x08U && tx[13] == 0x06U && tx[20] == 0x00U &&
	    tx[21] == 0x01U) {
		memset(g_net_rx_frame, 0, 60U);
		memcpy(&g_net_rx_frame[0], &tx[6], 6U);
		memcpy(&g_net_rx_frame[6], peer, 6U);
		g_net_rx_frame[12] = 0x08U;
		g_net_rx_frame[13] = 0x06U;
		g_net_rx_frame[14] = 0x00U;
		g_net_rx_frame[15] = 0x01U;
		g_net_rx_frame[16] = 0x08U;
		g_net_rx_frame[17] = 0x00U;
		g_net_rx_frame[18] = 6U;
		g_net_rx_frame[19] = 4U;
		g_net_rx_frame[20] = 0x00U;
		g_net_rx_frame[21] = 0x02U; /* ARP Reply */
		memcpy(&g_net_rx_frame[22], peer, 6U);
		memcpy(&g_net_rx_frame[28], &tx[38], 4U); /* SPA = requested TPA */
		memcpy(&g_net_rx_frame[32], &tx[22], 6U);
		memcpy(&g_net_rx_frame[38], &tx[28], 4U); /* TPA = requester SPA */
		g_net_rx_len = 60U;
	} else {
		/* 普通二层帧 (如链式 pbuf 测试帧): 交换源/目的 MAC 回环 */
		memcpy(g_net_rx_frame, tx, len);
		memcpy(&g_net_rx_frame[0], &tx[6], 6U);
		memcpy(&g_net_rx_frame[6], peer, 6U);
		g_net_rx_len = (uint16_t)len;
	}

	vusb_fire(rhport, HAL_USB_CLASS_NET, itf, HAL_USB_EVT_TX_READY | HAL_USB_EVT_RX_READY);
	return MINI_OK;
}

int hal_usb_net_recv(uint8_t rhport, uint8_t itf, void *frame, size_t max_len)
{
	if (itf != 0U || !frame || max_len == 0U)
		return MINI_ERR_INVAL;
	if (!hal_usb_is_ready(rhport) || g_net_rx_len == 0U)
		return 0;
	if ((size_t)g_net_rx_len > max_len) {
		g_net_rx_len = 0U;
		return MINI_ERR_NOSPC;
	}
	uint16_t n = g_net_rx_len;
	memcpy(frame, g_net_rx_frame, n);
	g_net_rx_len = 0U;
	return (int)n;
}

bool hal_usb_hid_is_ready(uint8_t rhport, uint8_t itf)
{
	return hal_usb_is_ready(rhport) && (itf < HAL_USB_MAX_ITF_PER_CLASS);
}

mt_err_t hal_usb_hid_write_report(uint8_t rhport, uint8_t itf, uint8_t report_id,
				  const void *report, size_t len)
{
	if (itf >= HAL_USB_MAX_ITF_PER_CLASS || !report || len == 0U || len > HAL_USB_HID_MAX_REPORT)
		return MINI_ERR_INVAL;
	if (!hal_usb_is_ready(rhport))
		return MINI_ERR_NODEV;

	const uint8_t *src = (const uint8_t *)report;
	for (size_t i = 0U; i < len; i++)
		g_hid_rx[itf][i] = (uint8_t)(src[i] ^ 0xFFU);
	g_hid_len[itf]	  = (uint8_t)len;
	g_hid_rep_id[itf] = report_id;
	vusb_fire(rhport, HAL_USB_CLASS_HID, itf, HAL_USB_EVT_TX_READY | HAL_USB_EVT_RX_READY);
	return MINI_OK;
}

int hal_usb_hid_read_report(uint8_t rhport, uint8_t itf, void *report, size_t max_len,
			    uint8_t *out_report_id)
{
	if (itf >= HAL_USB_MAX_ITF_PER_CLASS || !report || max_len == 0U)
		return MINI_ERR_INVAL;
	if (!hal_usb_is_ready(rhport) || g_hid_len[itf] == 0U)
		return 0;
	if ((size_t)g_hid_len[itf] > max_len) {
		g_hid_len[itf] = 0U;
		return MINI_ERR_NOSPC;
	}
	uint8_t n = g_hid_len[itf];
	memcpy(report, g_hid_rx[itf], n);
	if (out_report_id)
		*out_report_id = g_hid_rep_id[itf];
	g_hid_len[itf] = 0U;
	return (int)n;
}

#endif /* CONFIG_USB && !CONFIG_USB_TINYUSB */
