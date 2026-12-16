/**
 * @file hal_i2s_esp.c
 * @brief ESP 全系列 I2S HAL (基于 ESP-IDF v6.1 driver/i2s_std.h 官方库函数)
 * @note  ESP 全系列 移植要点:
 *        - cfg.spi 承载 I2S 控制器编号 (I2S_NUM_0 / I2S_NUM_1)
 *        - ck.pin=BCLK, ws.pin=WS(LRCLK), sd.pin=DOUT/DIN, mck.pin=MCLK (0 表示未接 -> I2S_GPIO_UNUSED)
 *        - 同步/环缓/异步传输均委托官方 i2s_channel_write() / i2s_channel_read() (内部全 DMA)
 *
 * +---------------------------------------------------------------------------------------------------------+
 * | VFS (vfs-i2s.c) DTS -> HAL 字段映射                                                                     |
 * +-------------+-----------------------------------------------+-------------------------------------------+
 * | 级别        | DTS 属性                                      | HAL 配置字段                              |
 * +-------------+-----------------------------------------------+-------------------------------------------+
 * | Host 必选   | i2s-base / i2s-clk                            | cfg.spi / cfg.spi_clk_periph              |
 * | Host 必选   | ws/ck/sd-{port,pin,clk,af}                    | cfg.{ws,ck,sd}.*                          |
 * | Host 可选   | mck-{port,pin,clk,af}                         | cfg.mck.*                                 |
 * | Host 可选   | max-transfer-samples / dma-{tx,rx}-cfg[14]    | cfg.{max_transfer_sz,dma_tx,dma_rx}       |
 * | Host 可选   | irqn / irqn-rx / irq-priority / it-enable     | cfg.{irqn,irqn_rx,irq_priority,it_enable} |
 * | Client 可选 | i2s-{mode,standard,data-format,mclk,freq,cpol}| dev_cfg.*                                 |
 * +-------------+-----------------------------------------------+-------------------------------------------+
 */

#include "hal_i2s.h"

#include "buffer.h"
#include "compiler_compat.h"
#include "soc/soc_caps.h"
#include "status.h"

#if SOC_I2S_SUPPORTED
#include "driver/i2s_std.h"
#include "esp_err.h"

#define ESP_I2S_HOST_MAX 3

struct esp_i2s_host_ctx
{
	i2s_chan_handle_t tx_chan;
	i2s_chan_handle_t rx_chan;
	uint8_t		  used;
	bool		  enabled;
};

static struct esp_i2s_host_ctx s_i2s_ctx[ESP_I2S_HOST_MAX];

static struct esp_i2s_host_ctx *esp_i2s_ctx_get(const struct hal_i2s_bus_host *host)
{
	if ((host == NULL) || (host->hw_idx < 0) || (host->hw_idx >= ESP_I2S_HOST_MAX))
		return NULL;
	return &s_i2s_ctx[host->hw_idx];
}

static void esp_i2s_hw_release(struct esp_i2s_host_ctx *ctx)
{
	if (ctx == NULL)
		return;
	if (ctx->tx_chan != NULL)
	{
		if (ctx->enabled)
			MINI_IGNORE_RESULT(i2s_channel_disable(ctx->tx_chan));
		MINI_IGNORE_RESULT(i2s_del_channel(ctx->tx_chan));
	}
	if (ctx->rx_chan != NULL)
	{
		if (ctx->enabled)
			MINI_IGNORE_RESULT(i2s_channel_disable(ctx->rx_chan));
		MINI_IGNORE_RESULT(i2s_del_channel(ctx->rx_chan));
	}
	MINI_IGNORE_RESULT(mini_mem_set(ctx, 0, sizeof(*ctx)));
}

/* -------------------------------------------------------------------------- */
/* Host / Device 生命周期                                                      */
/* -------------------------------------------------------------------------- */

mt_err_t hal_i2s_bus_host_init(struct hal_i2s_bus_host *host, int hw_idx,
			       const struct hal_i2s_bus_config *cfg)
{
	if ((host == NULL) || (cfg == NULL) || (hw_idx < 0) || (hw_idx >= ESP_I2S_HOST_MAX))
		return MINI_ERR_INVAL;

	if (s_i2s_ctx[hw_idx].used != 0U)
		esp_i2s_hw_release(&s_i2s_ctx[hw_idx]);

	MINI_IGNORE_RESULT(mini_mem_set(host, 0, sizeof(*host)));
	host->cfg	= *cfg;
	host->spi	= cfg->spi;
	host->hw_idx	= hw_idx;
	host->bus_ready = true;
	return MINI_OK;
}

mt_err_t hal_i2s_bus_host_deinit(struct hal_i2s_bus_host *host)
{
	struct esp_i2s_host_ctx *ctx;

	if (host == NULL)
		return MINI_ERR_INVAL;

	ctx = esp_i2s_ctx_get(host);
	if ((ctx != NULL) && (ctx->used != 0U))
		esp_i2s_hw_release(ctx);

	host->hw_inited = false;
	host->bus_ready = false;
	host->ref_count = 0;
	return MINI_OK;
}

mt_err_t hal_i2s_dev_init(struct hal_i2s_dev *pdev, struct hal_i2s_bus_host *host,
			  const struct hal_i2s_device_config *dev_cfg)
{
	if ((pdev == NULL) || (host == NULL) || (dev_cfg == NULL))
		return MINI_ERR_INVAL;

	while ((pdev->hw_open > 0) && (pdev->ctlr != NULL))
		MINI_IGNORE_RESULT(hal_i2s_dev_hw_close(pdev));

	MINI_IGNORE_RESULT(mini_mem_set(pdev, 0, sizeof(*pdev)));
	pdev->ctlr = host;
	pdev->cfg  = *dev_cfg;
	return MINI_OK;
}

mt_err_t hal_i2s_dev_deinit(struct hal_i2s_dev *pdev)
{
	if (pdev == NULL)
		return MINI_ERR_INVAL;
	while (pdev->hw_open > 0)
		MINI_IGNORE_RESULT(hal_i2s_dev_hw_close(pdev));
	MINI_IGNORE_RESULT(mini_mem_set(pdev, 0, sizeof(*pdev)));
	return MINI_OK;
}

mt_err_t hal_i2s_dev_hw_open(struct hal_i2s_dev *pdev)
{
	struct hal_i2s_bus_host *host;
	struct esp_i2s_host_ctx *ctx;
	i2s_chan_config_t	 chan_cfg;
	i2s_std_config_t	 std_cfg;
	uint32_t		 rate;
	esp_err_t		 err;

	if ((pdev == NULL) || (pdev->ctlr == NULL))
		return MINI_ERR_INVAL;

	host = pdev->ctlr;
	ctx  = esp_i2s_ctx_get(host);
	if (ctx == NULL)
		return MINI_ERR_INVAL;

	if (pdev->hw_open > 0)
	{
		pdev->hw_open++;
		return MINI_OK;
	}

	if (!ctx->used)
	{
		int	   port = (host->cfg.spi < (uintptr_t)ESP_I2S_HOST_MAX)
					  ? (int)host->cfg.spi
					  : I2S_NUM_AUTO;
		i2s_role_t role = (host->cfg.bus_role == HAL_I2S_BUS_ROLE_SLAVE) ? I2S_ROLE_SLAVE
										 : I2S_ROLE_MASTER;

		chan_cfg = (i2s_chan_config_t)I2S_CHANNEL_DEFAULT_CONFIG(port, role);
		err	 = i2s_new_channel(&chan_cfg, &ctx->tx_chan, &ctx->rx_chan);
		if (err != ESP_OK)
			return MINI_ERR_IO;

		rate = (pdev->cfg.audio_freq != 0U) ? pdev->cfg.audio_freq : 44100U;
		MINI_IGNORE_RESULT(mini_mem_set(&std_cfg, 0, sizeof(std_cfg)));
		std_cfg.clk_cfg	 = (i2s_std_clk_config_t)I2S_STD_CLK_DEFAULT_CONFIG(rate);
		std_cfg.slot_cfg = (i2s_std_slot_config_t)I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(
			I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO);
		std_cfg.gpio_cfg.mclk =
			(host->cfg.mck.pin != 0U) ? (gpio_num_t)host->cfg.mck.pin : I2S_GPIO_UNUSED;
		std_cfg.gpio_cfg.bclk =
			(host->cfg.ck.pin != 0U) ? (gpio_num_t)host->cfg.ck.pin : I2S_GPIO_UNUSED;
		std_cfg.gpio_cfg.ws =
			(host->cfg.ws.pin != 0U) ? (gpio_num_t)host->cfg.ws.pin : I2S_GPIO_UNUSED;
		std_cfg.gpio_cfg.dout =
			(host->cfg.sd.pin != 0U) ? (gpio_num_t)host->cfg.sd.pin : I2S_GPIO_UNUSED;
		std_cfg.gpio_cfg.din = I2S_GPIO_UNUSED;

		err = i2s_channel_init_std_mode(ctx->tx_chan, &std_cfg);
		if (err != ESP_OK)
		{
			esp_i2s_hw_release(ctx);
			return MINI_ERR_IO;
		}

		std_cfg.gpio_cfg.dout = I2S_GPIO_UNUSED;
		std_cfg.gpio_cfg.din  = (host->cfg.sd.pin != 0U) ? (gpio_num_t)host->cfg.sd.pin
								 : I2S_GPIO_UNUSED;
		err		      = i2s_channel_init_std_mode(ctx->rx_chan, &std_cfg);
		if (err != ESP_OK)
		{
			/* 仅 TX 有效时释放 RX 通道并保留 TX */
			MINI_IGNORE_RESULT(i2s_del_channel(ctx->rx_chan));
			ctx->rx_chan = NULL;
		}

		if (i2s_channel_enable(ctx->tx_chan) != ESP_OK)
		{
			esp_i2s_hw_release(ctx);
			return MINI_ERR_IO;
		}
		if (ctx->rx_chan != NULL)
			MINI_IGNORE_RESULT(i2s_channel_enable(ctx->rx_chan));

		ctx->used	 = 1U;
		ctx->enabled	 = true;
		host->hw_inited	 = true;
		host->active_cfg = pdev->cfg;
	}

	pdev->hw_open = 1;
	host->ref_count++;
	return MINI_OK;
}

mt_err_t hal_i2s_dev_hw_close(struct hal_i2s_dev *pdev)
{
	struct hal_i2s_bus_host *host;
	struct esp_i2s_host_ctx *ctx;

	if (pdev == NULL)
		return MINI_ERR_INVAL;
	if (pdev->hw_open <= 0)
		return MINI_OK;

	pdev->hw_open--;
	if (pdev->hw_open > 0)
		return MINI_OK;

	host = pdev->ctlr;
	if ((host != NULL) && (host->ref_count > 0))
	{
		host->ref_count--;
		if (host->ref_count == 0)
		{
			ctx = esp_i2s_ctx_get(host);
			if (ctx != NULL)
				esp_i2s_hw_release(ctx);
			host->hw_inited	   = false;
			host->circ_running = 0;
		}
	}
	return MINI_OK;
}

/* -------------------------------------------------------------------------- */
/* 同步 / DMA 环缓 / 异步传输                                                  */
/* -------------------------------------------------------------------------- */

mt_err_t hal_i2s_sync(struct hal_i2s_dev *pdev, const uint16_t *tx, uint16_t *rx, size_t samples,
		      uint32_t xfer_mode, uint32_t timeout_ms)
{
	struct esp_i2s_host_ctx *ctx;
	size_t			 bytes	  = samples * sizeof(uint16_t);
	size_t			 done	  = 0U;
	uint32_t		 tmo	  = (timeout_ms != 0U) ? timeout_ms : 1000U;
	esp_err_t		 err;

	MINI_UNUSED_PARAM(xfer_mode);
	if ((pdev == NULL) || (pdev->ctlr == NULL) || (samples == 0U) ||
	    ((tx == NULL) && (rx == NULL)))
		return MINI_ERR_INVAL;

	ctx = esp_i2s_ctx_get(pdev->ctlr);
	if ((ctx == NULL) || !ctx->enabled)
		return MINI_ERR_NODEV;

	if (tx != NULL)
	{
		if (ctx->tx_chan == NULL)
			return MINI_ERR_NOTSUPP;
		err = i2s_channel_write(ctx->tx_chan, tx, bytes, &done, tmo);
		if (err == ESP_ERR_TIMEOUT)
			return MINI_ERR_TIMEOUT;
		if (err != ESP_OK)
			return MINI_ERR_IO;
	}

	if (rx != NULL)
	{
		if (ctx->rx_chan == NULL)
			return MINI_ERR_NOTSUPP;
		err = i2s_channel_read(ctx->rx_chan, rx, bytes, &done, tmo);
		if (err == ESP_ERR_TIMEOUT)
			return MINI_ERR_TIMEOUT;
		if (err != ESP_OK)
			return MINI_ERR_IO;
	}

	return MINI_OK;
}

mt_err_t hal_i2s_set_dma_irq_mode(struct hal_i2s_dev *pdev, uint32_t mode)
{
	if ((pdev == NULL) || (pdev->ctlr == NULL) || (mode > HAL_I2S_IRQ_HT_TC))
		return MINI_ERR_INVAL;
	pdev->ctlr->irq_mode = mode;
	return MINI_OK;
}

mt_err_t hal_i2s_get_dma_irq_mode(struct hal_i2s_dev *pdev, uint32_t *mode_out)
{
	if ((pdev == NULL) || (pdev->ctlr == NULL) || (mode_out == NULL))
		return MINI_ERR_INVAL;
	*mode_out = pdev->ctlr->irq_mode;
	return MINI_OK;
}

mt_err_t hal_i2s_dma_circ_start(struct hal_i2s_dev *pdev, int tx_enable, int rx_enable)
{
	struct esp_i2s_host_ctx *ctx;

	MINI_UNUSED_PARAM(tx_enable);
	MINI_UNUSED_PARAM(rx_enable);
	if ((pdev == NULL) || (pdev->ctlr == NULL))
		return MINI_ERR_INVAL;

	ctx = esp_i2s_ctx_get(pdev->ctlr);
	if ((ctx == NULL) || !ctx->enabled)
		return MINI_ERR_NODEV;

	pdev->ctlr->circ_running = 1;
	return MINI_OK;
}

mt_err_t hal_i2s_dma_circ_stop(struct hal_i2s_dev *pdev)
{
	if ((pdev == NULL) || (pdev->ctlr == NULL))
		return MINI_ERR_INVAL;

	pdev->ctlr->circ_running = 0;
	return MINI_OK;
}

mt_err_t hal_i2s_dma_circ_write(struct hal_i2s_dev *pdev, const uint16_t *data, uint32_t count)
{
	if ((pdev == NULL) || (pdev->ctlr == NULL) || (data == NULL) || (count == 0U))
		return MINI_ERR_INVAL;
	if (pdev->ctlr->circ_running == 0)
		return MINI_ERR_NODEV;

	return hal_i2s_sync(pdev, data, NULL, (size_t)count, HAL_I2S_XFER_DMA, 100U);
}

mt_err_t hal_i2s_dma_circ_read(struct hal_i2s_dev *pdev, uint16_t *data, uint32_t count)
{
	if ((pdev == NULL) || (pdev->ctlr == NULL) || (data == NULL) || (count == 0U))
		return MINI_ERR_INVAL;
	if (pdev->ctlr->circ_running == 0)
		return MINI_ERR_NODEV;

	return hal_i2s_sync(pdev, NULL, data, (size_t)count, HAL_I2S_XFER_DMA, 100U);
}

mt_err_t hal_i2s_transfer_async(struct hal_i2s_dev *pdev, const uint16_t *tx, uint16_t *rx,
				size_t samples, hal_i2s_callback_t cb, void *userdata)
{
	mt_err_t ret;

	if ((pdev == NULL) || (pdev->ctlr == NULL) || (samples == 0U) ||
	    ((tx == NULL) && (rx == NULL)))
		return MINI_ERR_INVAL;

	pdev->async_tx	    = tx;
	pdev->async_rx	    = rx;
	pdev->async_samples = samples;
	pdev->async_cb	    = cb;
	pdev->async_user    = userdata;
	pdev->async_pending = 1;

	ret = hal_i2s_sync(pdev, tx, rx, samples, HAL_I2S_XFER_DMA, 1000U);
	if (ret != MINI_OK)
		pdev->async_pending = 0;
	return ret;
}

mt_err_t hal_i2s_transfer_poll(struct hal_i2s_dev *pdev, uint32_t timeout_ms)
{
	MINI_UNUSED_PARAM(timeout_ms);
	if (pdev == NULL)
		return MINI_ERR_INVAL;
	if (!pdev->async_pending)
		return MINI_OK;

	pdev->async_pending = 0;
	if (pdev->async_cb != NULL)
		pdev->async_cb(pdev, NULL, pdev->async_user);
	return MINI_OK;
}

#else /* !SOC_I2S_SUPPORTED */

mt_err_t hal_i2s_bus_host_init(struct hal_i2s_bus_host *h, int i, const struct hal_i2s_bus_config *c) { MINI_UNUSED_PARAM(h); MINI_UNUSED_PARAM(i); MINI_UNUSED_PARAM(c); return MINI_ERR_NOTSUPP; }
mt_err_t hal_i2s_bus_host_deinit(struct hal_i2s_bus_host *h) { MINI_UNUSED_PARAM(h); return MINI_ERR_NOTSUPP; }
mt_err_t hal_i2s_dev_init(struct hal_i2s_dev *p, struct hal_i2s_bus_host *h, const struct hal_i2s_device_config *c) { MINI_UNUSED_PARAM(p); MINI_UNUSED_PARAM(h); MINI_UNUSED_PARAM(c); return MINI_ERR_NOTSUPP; }
mt_err_t hal_i2s_dev_deinit(struct hal_i2s_dev *p) { MINI_UNUSED_PARAM(p); return MINI_ERR_NOTSUPP; }
mt_err_t hal_i2s_dev_hw_open(struct hal_i2s_dev *p) { MINI_UNUSED_PARAM(p); return MINI_ERR_NOTSUPP; }
mt_err_t hal_i2s_dev_hw_close(struct hal_i2s_dev *p) { MINI_UNUSED_PARAM(p); return MINI_ERR_NOTSUPP; }
mt_err_t hal_i2s_sync(struct hal_i2s_dev *p, const uint16_t *t, uint16_t *r, size_t s, uint32_t m, uint32_t to) { MINI_UNUSED_PARAM(p); MINI_UNUSED_PARAM(t); MINI_UNUSED_PARAM(r); MINI_UNUSED_PARAM(s); MINI_UNUSED_PARAM(m); MINI_UNUSED_PARAM(to); return MINI_ERR_NOTSUPP; }
mt_err_t hal_i2s_set_dma_irq_mode(struct hal_i2s_dev *p, uint32_t m) { MINI_UNUSED_PARAM(p); MINI_UNUSED_PARAM(m); return MINI_ERR_NOTSUPP; }
mt_err_t hal_i2s_get_dma_irq_mode(struct hal_i2s_dev *p, uint32_t *m) { MINI_UNUSED_PARAM(p); MINI_UNUSED_PARAM(m); return MINI_ERR_NOTSUPP; }
mt_err_t hal_i2s_dma_circ_start(struct hal_i2s_dev *p, int tx, int rx) { MINI_UNUSED_PARAM(p); MINI_UNUSED_PARAM(tx); MINI_UNUSED_PARAM(rx); return MINI_ERR_NOTSUPP; }
mt_err_t hal_i2s_dma_circ_stop(struct hal_i2s_dev *p) { MINI_UNUSED_PARAM(p); return MINI_ERR_NOTSUPP; }
mt_err_t hal_i2s_dma_circ_write(struct hal_i2s_dev *p, const uint16_t *d, uint32_t c) { MINI_UNUSED_PARAM(p); MINI_UNUSED_PARAM(d); MINI_UNUSED_PARAM(c); return MINI_ERR_NOTSUPP; }
mt_err_t hal_i2s_dma_circ_read(struct hal_i2s_dev *p, uint16_t *d, uint32_t c) { MINI_UNUSED_PARAM(p); MINI_UNUSED_PARAM(d); MINI_UNUSED_PARAM(c); return MINI_ERR_NOTSUPP; }
mt_err_t hal_i2s_transfer_async(struct hal_i2s_dev *p, const uint16_t *t, uint16_t *r, size_t s, hal_i2s_callback_t cb, void *u) { MINI_UNUSED_PARAM(p); MINI_UNUSED_PARAM(t); MINI_UNUSED_PARAM(r); MINI_UNUSED_PARAM(s); MINI_UNUSED_PARAM(cb); MINI_UNUSED_PARAM(u); return MINI_ERR_NOTSUPP; }
mt_err_t hal_i2s_transfer_poll(struct hal_i2s_dev *p, uint32_t to) { MINI_UNUSED_PARAM(p); MINI_UNUSED_PARAM(to); return MINI_ERR_NOTSUPP; }

#endif /* SOC_I2S_SUPPORTED */
