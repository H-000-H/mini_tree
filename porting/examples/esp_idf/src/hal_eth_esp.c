/**
 * @file hal_eth_esp.c
 * @brief ESP 全系列 Ethernet HAL (基于 ESP-IDF esp_eth.h + esp_eth_mac_esp.h + esp_eth_phy.h 官方库函数)
 * @note  ESP32 移植要点:
 *        - 委托 esp_eth_mac_new_esp32() + esp_eth_phy_new_generic() + esp_eth_driver_install()
 *        - 通过 esp_eth_update_input_path() 将二层原始帧压入内部环形队列, 同步触发用户 rx_cb
 *        - open/close 委托 esp_eth_start() / esp_eth_stop()
 *
 * +---------------------------------------------------------------------+
 * | VFS (vfs-eth.c) DTS -> HAL 字段映射                                 |
 * +------+------------------------------------+-------------------------+
 * | 级别 | DTS 属性                           | HAL 配置字段            |
 * +------+------------------------------------+-------------------------+
 * | 必选 | eth-base                           | cfg.base_addr           |
 * | 可选 | eth-clk                            | cfg.clk_reg             |
 * | 可选 | phy-addr / phy-mode (0=RMII,1=MII) | cfg.phy_addr / cfg.mode |
 * | 可选 | mtu / flags                        | cfg.mtu / cfg.flags     |
 * | 可选 | mac-addr[6]                        | cfg.mac[0..5]           |
 * +------+------------------------------------+-------------------------+
 */

#include "hal_eth.h"

#include "compiler_compat.h"
#include "soc/soc_caps.h"
#include "status.h"

#if SOC_EMAC_SUPPORTED
#include "esp_err.h"
#include "esp_eth.h"
#include "esp_eth_mac_esp.h"
#include "esp_eth_phy.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include <stdlib.h>

#define ESP_ETH_RX_Q_DEPTH 8

struct esp_eth_rx_pkt
{
	uint8_t *buf;
	uint32_t len;
};

struct esp_eth_ctx
{
	esp_eth_handle_t   handle;
	esp_eth_mac_t	  *mac;
	esp_eth_phy_t	  *phy;
	QueueHandle_t	   rx_q;
	struct hal_eth_dev *dev;
};

static struct esp_eth_ctx s_eth_ctx;

static esp_err_t esp_eth_input_cb(esp_eth_handle_t hdl, uint8_t *buffer, uint32_t length,
				  void *priv)
{
	struct esp_eth_ctx   *ctx = (struct esp_eth_ctx *)priv;
	struct esp_eth_rx_pkt pkt;

	MINI_UNUSED_PARAM(hdl);
	if ((ctx == NULL) || (ctx->rx_q == NULL) || (buffer == NULL) || (length == 0U))
	{
		free(buffer);
		return ESP_OK;
	}

	pkt.buf = buffer;
	pkt.len = length;
	if (xQueueSend(ctx->rx_q, &pkt, 0) != pdTRUE)
	{
		free(buffer);
		return ESP_OK;
	}

	if ((ctx->dev != NULL) && (ctx->dev->rx_cb != NULL))
		ctx->dev->rx_cb(ctx->dev->rx_ctx);
	return ESP_OK;
}

static void esp_eth_flush_rx_q(struct esp_eth_ctx *ctx)
{
	struct esp_eth_rx_pkt pkt;

	if ((ctx == NULL) || (ctx->rx_q == NULL))
		return;
	while (xQueueReceive(ctx->rx_q, &pkt, 0) == pdTRUE)
		free(pkt.buf);
}

mt_err_t hal_eth_init(struct hal_eth_dev *pdev, const struct hal_eth_config *cfg)
{
	eth_mac_config_t	 mac_cfg	= ETH_MAC_DEFAULT_CONFIG();
	eth_esp32_emac_config_t	 esp32_emac_cfg = ETH_ESP32_EMAC_DEFAULT_CONFIG();
	eth_phy_config_t	 phy_cfg	= ETH_PHY_DEFAULT_CONFIG();
	esp_eth_config_t	 eth_cfg;

	if ((pdev == NULL) || (cfg == NULL))
		return MINI_ERR_INVAL;

	/* 重复 init 时先在保留 is_open 状态的前提下完整 deinit，避免跳过 eth_stop 导致泄漏 */
	if (s_eth_ctx.handle != NULL)
		MINI_IGNORE_RESULT(hal_eth_deinit(s_eth_ctx.dev != NULL ? s_eth_ctx.dev : pdev));

	MINI_IGNORE_RESULT(mini_mem_set(pdev, 0, sizeof(*pdev)));
	pdev->cfg = *cfg;
	if (pdev->cfg.mtu == 0U)
		pdev->cfg.mtu = HAL_ETH_DEFAULT_MTU;

	s_eth_ctx.rx_q = xQueueCreate(ESP_ETH_RX_Q_DEPTH, sizeof(struct esp_eth_rx_pkt));
	if (s_eth_ctx.rx_q == NULL)
		return MINI_ERR_NOMEM;

	phy_cfg.phy_addr = (int32_t)cfg->phy_addr;
	s_eth_ctx.mac	 = esp_eth_mac_new_esp32(&esp32_emac_cfg, &mac_cfg);
	s_eth_ctx.phy	 = esp_eth_phy_new_generic(&phy_cfg);
	if ((s_eth_ctx.mac == NULL) || (s_eth_ctx.phy == NULL))
		goto err_clean;

	eth_cfg		     = (esp_eth_config_t)ETH_DEFAULT_CONFIG(s_eth_ctx.mac, s_eth_ctx.phy);
	eth_cfg.stack_input  = esp_eth_input_cb;
	if (esp_eth_driver_install(&eth_cfg, &s_eth_ctx.handle) != ESP_OK)
		goto err_clean;

	MINI_IGNORE_RESULT(esp_eth_update_input_path(s_eth_ctx.handle, esp_eth_input_cb, &s_eth_ctx));
	if ((cfg->mac[0] | cfg->mac[1] | cfg->mac[2] | cfg->mac[3] | cfg->mac[4] | cfg->mac[5]) !=
	    0U)
	{
		MINI_IGNORE_RESULT(
			esp_eth_ioctl(s_eth_ctx.handle, ETH_CMD_S_MAC_ADDR, (void *)cfg->mac));
	}

	s_eth_ctx.dev = pdev;
	return MINI_OK;

err_clean:
	if (s_eth_ctx.mac != NULL)
		s_eth_ctx.mac->del(s_eth_ctx.mac);
	if (s_eth_ctx.phy != NULL)
		s_eth_ctx.phy->del(s_eth_ctx.phy);
	if (s_eth_ctx.rx_q != NULL)
		vQueueDelete(s_eth_ctx.rx_q);
	MINI_IGNORE_RESULT(mini_mem_set(&s_eth_ctx, 0, sizeof(s_eth_ctx)));
	return MINI_ERR_IO;
}

mt_err_t hal_eth_deinit(struct hal_eth_dev *pdev)
{
	if (pdev == NULL)
		return MINI_ERR_INVAL;

	if (pdev->is_open)
		MINI_IGNORE_RESULT(hal_eth_close(pdev));

	if (s_eth_ctx.handle != NULL)
		MINI_IGNORE_RESULT(esp_eth_driver_uninstall(s_eth_ctx.handle));
	if (s_eth_ctx.mac != NULL)
		s_eth_ctx.mac->del(s_eth_ctx.mac);
	if (s_eth_ctx.phy != NULL)
		s_eth_ctx.phy->del(s_eth_ctx.phy);
	if (s_eth_ctx.rx_q != NULL)
	{
		esp_eth_flush_rx_q(&s_eth_ctx);
		vQueueDelete(s_eth_ctx.rx_q);
	}

	MINI_IGNORE_RESULT(mini_mem_set(&s_eth_ctx, 0, sizeof(s_eth_ctx)));
	MINI_IGNORE_RESULT(mini_mem_set(pdev, 0, sizeof(*pdev)));
	return MINI_OK;
}

mt_err_t hal_eth_open(struct hal_eth_dev *pdev)
{
	if ((pdev == NULL) || (s_eth_ctx.handle == NULL))
		return MINI_ERR_INVAL;
	if (pdev->is_open)
		return MINI_OK;

	if (esp_eth_start(s_eth_ctx.handle) != ESP_OK)
		return MINI_ERR_IO;

	pdev->is_open = true;
	return MINI_OK;
}

mt_err_t hal_eth_close(struct hal_eth_dev *pdev)
{
	if (pdev == NULL)
		return MINI_ERR_INVAL;
	if (!pdev->is_open)
		return MINI_OK;

	if (s_eth_ctx.handle != NULL)
		MINI_IGNORE_RESULT(esp_eth_stop(s_eth_ctx.handle));

	esp_eth_flush_rx_q(&s_eth_ctx);
	pdev->is_open = false;
	return MINI_OK;
}

mt_err_t hal_eth_send_frame(struct hal_eth_dev *pdev, const void *frame, size_t len)
{
	if ((pdev == NULL) || (frame == NULL) || (len == 0U))
		return MINI_ERR_INVAL;
	if (!pdev->is_open || (s_eth_ctx.handle == NULL))
		return MINI_ERR_NODEV;

	if (esp_eth_transmit(s_eth_ctx.handle, (void *)frame, len) != ESP_OK)
		return MINI_ERR_IO;
	return MINI_OK;
}

mt_err_t hal_eth_recv_frame(struct hal_eth_dev *pdev, void *buf, size_t buf_size, size_t *out_len)
{
	struct esp_eth_rx_pkt pkt;

	if ((pdev == NULL) || (buf == NULL) || (buf_size == 0U) || (out_len == NULL))
		return MINI_ERR_INVAL;
	if (!pdev->is_open || (s_eth_ctx.rx_q == NULL))
		return MINI_ERR_NODEV;

	if (xQueueReceive(s_eth_ctx.rx_q, &pkt, 0) != pdTRUE)
	{
		*out_len = 0U;
		return MINI_ERR_AGAIN;
	}

	size_t n = (pkt.len < buf_size) ? (size_t)pkt.len : buf_size;
	if ((pkt.buf != NULL) && (n > 0U))
		MINI_IGNORE_RESULT(mini_mem_copy(buf, pkt.buf, n));
	free(pkt.buf);
	*out_len = n;
	return MINI_OK;
}

mt_err_t hal_eth_get_link(struct hal_eth_dev *pdev, struct hal_eth_link_info *info)
{
	eth_speed_t  spd = ETH_SPEED_100M;
	eth_duplex_t dup = ETH_DUPLEX_FULL;

	if ((pdev == NULL) || (info == NULL))
		return MINI_ERR_INVAL;

	MINI_IGNORE_RESULT(mini_mem_set(info, 0, sizeof(*info)));
	if (s_eth_ctx.handle == NULL)
		return MINI_OK;

	if (esp_eth_ioctl(s_eth_ctx.handle, ETH_CMD_G_SPEED, &spd) == ESP_OK)
		info->speed_mbps = (spd == ETH_SPEED_10M) ? 10U : 100U;
	if (esp_eth_ioctl(s_eth_ctx.handle, ETH_CMD_G_DUPLEX_MODE, &dup) == ESP_OK)
		info->full_duplex = (dup == ETH_DUPLEX_FULL);
	info->link_up = pdev->is_open;
	return MINI_OK;
}

mt_err_t hal_eth_get_mac(const struct hal_eth_dev *pdev, uint8_t mac_out[HAL_ETH_MAC_LEN])
{
	if ((pdev == NULL) || (mac_out == NULL))
		return MINI_ERR_INVAL;

	if ((s_eth_ctx.handle != NULL) &&
	    (esp_eth_ioctl(s_eth_ctx.handle, ETH_CMD_G_MAC_ADDR, mac_out) == ESP_OK))
		return MINI_OK;

	MINI_IGNORE_RESULT(mini_mem_copy(mac_out, pdev->cfg.mac, HAL_ETH_MAC_LEN));
	return MINI_OK;
}

mt_err_t hal_eth_set_rx_callback(struct hal_eth_dev *pdev, hal_eth_rx_cb_t cb, void *ctx)
{
	if (pdev == NULL)
		return MINI_ERR_INVAL;

	pdev->rx_cb  = cb;
	pdev->rx_ctx = ctx;
	return MINI_OK;
}

#else /* !SOC_EMAC_SUPPORTED */

mt_err_t hal_eth_init(struct hal_eth_dev *p, const struct hal_eth_config *c) { MINI_UNUSED_PARAM(p); MINI_UNUSED_PARAM(c); return MINI_ERR_NOTSUPP; }
mt_err_t hal_eth_deinit(struct hal_eth_dev *p) { MINI_UNUSED_PARAM(p); return MINI_ERR_NOTSUPP; }
mt_err_t hal_eth_open(struct hal_eth_dev *p) { MINI_UNUSED_PARAM(p); return MINI_ERR_NOTSUPP; }
mt_err_t hal_eth_close(struct hal_eth_dev *p) { MINI_UNUSED_PARAM(p); return MINI_ERR_NOTSUPP; }
mt_err_t hal_eth_send_frame(struct hal_eth_dev *p, const void *f, size_t l) { MINI_UNUSED_PARAM(p); MINI_UNUSED_PARAM(f); MINI_UNUSED_PARAM(l); return MINI_ERR_NOTSUPP; }
mt_err_t hal_eth_recv_frame(struct hal_eth_dev *p, void *b, size_t s, size_t *o) { MINI_UNUSED_PARAM(p); MINI_UNUSED_PARAM(b); MINI_UNUSED_PARAM(s); MINI_UNUSED_PARAM(o); return MINI_ERR_NOTSUPP; }
mt_err_t hal_eth_get_link(struct hal_eth_dev *p, struct hal_eth_link_info *i) { MINI_UNUSED_PARAM(p); MINI_UNUSED_PARAM(i); return MINI_ERR_NOTSUPP; }
mt_err_t hal_eth_get_mac(const struct hal_eth_dev *p, uint8_t m[HAL_ETH_MAC_LEN]) { MINI_UNUSED_PARAM(p); MINI_UNUSED_PARAM(m); return MINI_ERR_NOTSUPP; }
mt_err_t hal_eth_set_rx_callback(struct hal_eth_dev *p, hal_eth_rx_cb_t cb, void *ctx) { MINI_UNUSED_PARAM(p); MINI_UNUSED_PARAM(cb); MINI_UNUSED_PARAM(ctx); return MINI_ERR_NOTSUPP; }

#endif /* SOC_EMAC_SUPPORTED */
