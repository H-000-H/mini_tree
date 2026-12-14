/**
 * @file ethif.c
 * @author H-000-H
 * @brief 片内以太网 lwIP 接口实现 (遵循 net -> VFS(device_*) -> hal_eth 分层)
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "ethif.h"

#include "board_define_eth.h"
#include "device.h"
#include "lwip/etharp.h"
#include "lwip/netif.h"
#include "lwip/pbuf.h"
#include "mini_slot.h"
#include "netif/ethernet.h"
#include "system_log.h"
#include "vfs-eth.h"

#define ETHIF_FRAME_MAX 1536U
#define ETHIF_TX_TIMEOUT_MS 100U
#define ETHIF_RX_TIMEOUT_MS 0U

static const char *const tag = "ethif";

#define ETHIF_NETIF_MAX ETH_VFS_POOL
static struct netif eth_netif_pool[ETHIF_NETIF_MAX];
static uint8_t	    eth_netif_used[(ETHIF_NETIF_MAX + 7) / 8] MINI_ALIGNED(4);
static mini_slot_t  eth_netif_ctrl MINI_ALIGNED(4);
static uint8_t	    eth_tx_scratch[ETHIF_FRAME_MAX];
static uint8_t	    eth_rx_scratch[ETHIF_FRAME_MAX];

mini_pre_execution(MINI_PRE_EXEC_PRIO_RES_POOL) static void ethif_pool_boot(void)
{
	MINI_IGNORE_RESULT(mini_slot_init(&eth_netif_ctrl, eth_netif_used, ETHIF_NETIF_MAX));
}

static struct device *ethif_dev(const struct netif *netif)
{
	return netif ? (struct device *)netif->state : NULL;
}

static err_t ethif_link_output(struct netif *netif, struct pbuf *p)
{
	struct device *dev = ethif_dev(netif);
	if (!dev || !p)
		return ERR_ARG;
	if (p->tot_len > ETHIF_FRAME_MAX)
		return ERR_BUF;

	const void *payload = p->payload;
	if (p->next != NULL) {
		pbuf_copy_partial(p, eth_tx_scratch, p->tot_len, 0U);
		payload = eth_tx_scratch;
	}

	int sent = device_write(dev, payload, p->tot_len, ETHIF_TX_TIMEOUT_MS);
	if (sent < 0) {
		MT_LOG_ERROR(tag, "ethif link_output device_write failed: %d", sent);
		return ERR_IF;
	}
	return ERR_OK;
}

err_t ethif_input(struct netif *netif, const uint8_t *frame, size_t len)
{
	if (!netif || !frame || len == 0U)
		return ERR_ARG;

	struct pbuf *p = pbuf_alloc(PBUF_RAW, (u16_t)len, PBUF_POOL);
	if (!p) {
		MT_LOG_ERROR(tag, "ethif_input pbuf_alloc failed (%u)", (unsigned)len);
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

err_t ethif_init(struct netif *netif)
{
	struct device *dev = ethif_dev(netif);
	if (!dev)
		return ERR_ARG;

	struct hal_eth_config cfg;
	if (device_ioctl(dev, ETH_CMD_GET_INFO, &cfg, sizeof(cfg), 0U) != MINI_OK)
		return ERR_IF;

	uint8_t mac[HAL_ETH_MAC_LEN];
	if (device_ioctl(dev, ETH_CMD_GET_MAC, mac, sizeof(mac), 0U) != MINI_OK)
		return ERR_IF;

	netif->name[0]	  = 'e';
	netif->name[1]	  = 'n';
	netif->output	  = etharp_output;
	netif->linkoutput = ethif_link_output;
	netif->input	  = ethernet_input;
	netif->mtu	  = (u16_t)((cfg.mtu > 14U) ? (cfg.mtu - 14U) : 1500U);
	netif->hwaddr_len = HAL_ETH_MAC_LEN;
	mini_mem_copy(netif->hwaddr, mac, HAL_ETH_MAC_LEN);
	netif->flags = NETIF_FLAG_BROADCAST | NETIF_FLAG_ETHARP | NETIF_FLAG_ETHERNET;

	struct hal_eth_link_info link = { 0 };
	if (device_ioctl(dev, ETH_CMD_GET_LINK, &link, sizeof(link), 0U) == MINI_OK && link.link_up)
		netif->flags |= NETIF_FLAG_LINK_UP;

	return ERR_OK;
}

mt_err_t ethif_init_device(struct device *dev, struct netif **out_netif)
{
	if (!dev || IS_ERR(dev))
		return MINI_ERR_INVAL;

	mt_err_t ret = device_open(dev, 0U);
	if (ret != MINI_OK)
		return ret;

	int idx = mini_slot_claim(&eth_netif_ctrl);
	if (idx < 0) {
		MINI_IGNORE_RESULT(device_close(dev));
		return MINI_ERR_NOMEM;
	}

	mini_mem_set(&eth_netif_pool[idx], 0, sizeof(eth_netif_pool[idx]));
	struct netif *nif =
		netif_add(&eth_netif_pool[idx], NULL, NULL, NULL, dev, ethif_init, ethernet_input);
	if (!nif) {
		MINI_IGNORE_RESULT(mini_slot_release(&eth_netif_ctrl, idx));
		MINI_IGNORE_RESULT(device_close(dev));
		return MINI_ERR_IO;
	}

	netif_set_default(nif);
	netif_set_up(nif);
	if (out_netif)
		*out_netif = nif;
	return MINI_OK;
}

mt_err_t ethif_init_dev(const char *dev_name, struct netif **out_netif)
{
	if (!dev_name)
		return MINI_ERR_INVAL;

	struct device *dev = device_find_by_label(dev_name);
	if (IS_ERR(dev))
		return PTR_ERR(dev);

	return ethif_init_device(dev, out_netif);
}

int ethif_poll(struct netif *netif)
{
	struct device *dev = ethif_dev(netif);
	if (!dev || !netif)
		return 0;

	struct hal_eth_link_info link = { 0 };
	if (device_ioctl(dev, ETH_CMD_GET_LINK, &link, sizeof(link), 0U) == MINI_OK) {
		bool was_up = netif_is_link_up(netif);
		if (link.link_up && !was_up)
			netif_set_link_up(netif);
		else if (!link.link_up && was_up)
			netif_set_link_down(netif);
	}

	int frames = 0;
	for (;;) {
		int len = device_read(dev, eth_rx_scratch, sizeof(eth_rx_scratch),
				      ETHIF_RX_TIMEOUT_MS);
		if (len <= 0)
			break;
		if (ethif_input(netif, eth_rx_scratch, (size_t)len) == ERR_OK)
			frames++;
	}
	return frames;
}
