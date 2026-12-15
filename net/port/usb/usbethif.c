/**
 * @file usbethif.c
 * @author H-000-H
 * @brief USB CDC-ECM / RNDIS / NCM 虚拟网卡 lwIP netif 驱动
 * @note  修复项:
 *        1. 使用 pbuf_copy_partial 支持链式 pbuf 发送 (TCP/UDP 协议头 + 载荷不再 ERR_BUF 丢包);
 *        2. 通过 device_ioctl(USB_CMD_GET_MAC / GET_MTU / GET_STATUS) 读取 DTS MAC 与实时枚举链路状态;
 *        3. 非阻塞 poll 批量排空接收队列, 裸机与 RTOS 通用。
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "usbethif.h"

#include "board_define_usb.h"
#include "config.h"
#include "device.h"
#include "lwip/etharp.h"
#include "lwip/netif.h"
#include "lwip/pbuf.h"
#include "mini_slot.h"
#include "netif/ethernet.h"
#include "status.h"
#include "system_log.h"
#include "vfs-usb.h"

static const char *const tag = "usb_ethif";

#define USBETHIF_NETIF_MAX ((DTC_GEN_COUNT_MT_USB_CDC_ECM) > 0 ? (DTC_GEN_COUNT_MT_USB_CDC_ECM) : 1)
#define USBETHIF_FRAME_MAX 1536U

#ifdef CONFIG_USB_NET_TX_TIMEOUT_MS
#define USBETHIF_TX_TIMEOUT_MS ((uint32_t)CONFIG_USB_NET_TX_TIMEOUT_MS)
#else
#define USBETHIF_TX_TIMEOUT_MS 100U
#endif

#ifdef CONFIG_USB_NET_RX_TIMEOUT_MS
#define USBETHIF_RX_TIMEOUT_MS ((uint32_t)CONFIG_USB_NET_RX_TIMEOUT_MS)
#else
#define USBETHIF_RX_TIMEOUT_MS 0U
#endif

static struct netif usb_netif_pool[USBETHIF_NETIF_MAX];
static uint8_t	    usb_netif_used[(USBETHIF_NETIF_MAX + 7) / 8] MINI_ALIGNED(4);
static mini_slot_t  usb_netif_ctrl MINI_ALIGNED(4);
static uint8_t	    usb_tx_scratch[USBETHIF_FRAME_MAX] MINI_ALIGNED(4);
static uint8_t	    usb_rx_scratch[USBETHIF_FRAME_MAX] MINI_ALIGNED(4);

static const uint8_t fallback_mac[HAL_USB_MAC_LEN] = {
#ifdef CONFIG_USB_NET_MAC0
	CONFIG_USB_NET_MAC0, CONFIG_USB_NET_MAC1, CONFIG_USB_NET_MAC2,
	CONFIG_USB_NET_MAC3, CONFIG_USB_NET_MAC4, CONFIG_USB_NET_MAC5
#else
	0x02U, 0x00U, 0x00U, 0x00U, 0x00U, 0x01U
#endif
};

mini_pre_execution(MINI_PRE_EXEC_PRIO_RES_POOL) static void usb_ethif_pool_boot(void)
{
	MINI_IGNORE_RESULT(mini_slot_init(&usb_netif_ctrl, usb_netif_used, USBETHIF_NETIF_MAX));
}

static struct device *usb_ethif_dev(const struct netif *netif)
{
	return netif ? (struct device *)netif->state : NULL;
}

static err_t usb_ethif_link_output(struct netif *netif, struct pbuf *p)
{
	struct device *dev = usb_ethif_dev(netif);

	if (!dev || !p)
		return ERR_ARG;
	if (p->tot_len == 0U || p->tot_len > USBETHIF_FRAME_MAX)
		return ERR_BUF;

	const void *payload = p->payload;
	if (p->next != NULL) {
		if (pbuf_copy_partial(p, usb_tx_scratch, p->tot_len, 0U) != p->tot_len)
			return ERR_BUF;
		payload = usb_tx_scratch;
	}

	int sent = device_write(dev, payload, p->tot_len, USBETHIF_TX_TIMEOUT_MS);
	if (sent < 0) {
		MT_LOG_WARN(tag, "device_write failed: %d", sent);
		return ERR_IF;
	}
	return ERR_OK;
}

err_t usb_ethif_input(struct netif *netif, const uint8_t *frame, size_t len)
{
	if (!netif || !frame || len == 0U)
		return ERR_ARG;

	struct pbuf *p = pbuf_alloc(PBUF_RAW, (u16_t)len, PBUF_POOL);
	if (!p) {
		MT_LOG_ERROR(tag, "pbuf_alloc failed (%u)", (unsigned)len);
		return ERR_BUF;
	}

	if (pbuf_take(p, frame, (u16_t)len) != ERR_OK) {
		pbuf_free(p);
		return ERR_BUF;
	}

	if (netif->input(p, netif) != ERR_OK) {
		pbuf_free(p);
		return ERR_IF;
	}
	return ERR_OK;
}

err_t usb_ethif_init(struct netif *netif)
{
	struct device *dev = usb_ethif_dev(netif);
	if (!netif || !dev)
		return ERR_ARG;

	uint8_t mac[HAL_USB_MAC_LEN];
	if (device_ioctl(dev, USB_CMD_GET_MAC, mac, sizeof(mac), 0U) != MINI_OK)
		MINI_IGNORE_RESULT(mini_mem_copy(mac, fallback_mac, sizeof(mac)));

	uint16_t l2_mtu = HAL_USB_DEFAULT_MTU;
	MINI_IGNORE_RESULT(device_ioctl(dev, USB_CMD_GET_MTU, &l2_mtu, sizeof(l2_mtu), 0U));

	netif->name[0]	  = 'u';
	netif->name[1]	  = 's';
	netif->output	  = etharp_output;
	netif->linkoutput = usb_ethif_link_output;
	netif->input	  = ethernet_input;
	netif->mtu	  = (u16_t)((l2_mtu > 14U) ? (l2_mtu - 14U) : 1500U);
	netif->hwaddr_len = HAL_USB_MAC_LEN;
	MINI_IGNORE_RESULT(mini_mem_copy(netif->hwaddr, mac, HAL_USB_MAC_LEN));
	netif->flags = NETIF_FLAG_BROADCAST | NETIF_FLAG_ETHARP | NETIF_FLAG_ETHERNET;

	struct vfs_usb_status st = { 0 };
	if (device_ioctl(dev, USB_CMD_GET_STATUS, &st, sizeof(st), 0U) == MINI_OK && st.connected)
		netif->flags |= NETIF_FLAG_LINK_UP;

	return ERR_OK;
}

mt_err_t usb_ethif_init_device(struct device *dev, struct netif **out_netif)
{
	if (!dev || IS_ERR(dev))
		return MINI_ERR_INVAL;

	mt_err_t ret = device_open(dev, 0U);
	if (ret != MINI_OK)
		return ret;

	int idx = mini_slot_claim(&usb_netif_ctrl);
	if (idx < 0) {
		MINI_IGNORE_RESULT(device_close(dev));
		return MINI_ERR_NOMEM;
	}

	mini_mem_set(&usb_netif_pool[idx], 0, sizeof(usb_netif_pool[idx]));
	struct netif *nif = netif_add(&usb_netif_pool[idx], NULL, NULL, NULL, dev, usb_ethif_init,
				      ethernet_input);
	if (!nif) {
		MINI_IGNORE_RESULT(mini_slot_release(&usb_netif_ctrl, idx));
		MINI_IGNORE_RESULT(device_close(dev));
		return MINI_ERR_IO;
	}

	netif_set_default(nif);
	netif_set_up(nif);
	if (out_netif)
		*out_netif = nif;
	return MINI_OK;
}

int usb_ethif_init_dev(const char *dev_name)
{
	if (!dev_name)
		return -1;

	struct device *dev = device_find_by_label(dev_name);
	if (IS_ERR(dev)) {
		MT_LOG_ERROR(tag, "USB eth '%s' not found: %d", dev_name, (int)PTR_ERR(dev));
		return -1;
	}
	return (usb_ethif_init_device(dev, NULL) == MINI_OK) ? 0 : -1;
}

int usb_ethif_poll(struct netif *netif)
{
	struct device *dev = usb_ethif_dev(netif);
	if (!dev || !netif)
		return 0;

	struct vfs_usb_status st = { 0 };
	if (device_ioctl(dev, USB_CMD_GET_STATUS, &st, sizeof(st), 0U) == MINI_OK) {
		bool was_up = netif_is_link_up(netif);
		if (st.connected && !was_up)
			netif_set_link_up(netif);
		else if (!st.connected && was_up)
			netif_set_link_down(netif);
	}

	int frames = 0;
	for (;;) {
		int len = device_read(dev, usb_rx_scratch, sizeof(usb_rx_scratch),
				      USBETHIF_RX_TIMEOUT_MS);
		if (len <= 0)
			break;
		if (usb_ethif_input(netif, usb_rx_scratch, (size_t)len) == ERR_OK)
			frames++;
	}
	return frames;
}
