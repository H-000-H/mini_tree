/**
 * @file hal_i2c_esp.c
 * @brief ESP 全系列 I2C HAL (基于 ESP-IDF v6.1 driver/i2c_master.h + driver/i2c_slave.h 官方库函数)
 * @note  ESP 全系列 移植要点:
 *        - cfg.i2c 承载 I2C_NUM_0 / I2C_NUM_1; scl.pin / sda.pin 为 SoC GPIO 编号
 *        - Master 模式走 i2c_new_master_bus() + i2c_master_bus_add_device()
 *        - Slave 模式走 i2c_new_slave_device() + on_receive ISR 回调入队 + i2c_slave_write()
 *        - 新驱动内部自动调度传输, 独立 STM32 风格 DMA 接口返回 NOTSUPP
 *
 * +-------------------------------------------------------------------------------------------------+
 * | VFS (vfs-i2c.c) DTS -> HAL 字段映射                                                             |
 * +-------------+-----------------------------------------------+-----------------------------------+
 * | 级别        | DTS 属性                                      | HAL 配置字段                      |
 * +-------------+-----------------------------------------------+-----------------------------------+
 * | Host 必选   | i2c-base / i2c-clk                            | cfg.i2c / cfg.i2c_clk_periph      |
 * | Host 必选   | scl-{port,pin,clk,af} / sda-{port,pin,clk,af} | cfg.scl.* / cfg.sda.*             |
 * | Host 可选   | scl/sda-{output-type,speed,mode,pull}         | cfg.{scl,sda}.*                   |
 * | Host 可选   | clock-frequency / duty-cycle / own-address    | cfg.{clock_speed_hz,duty_cycle,*} |
 * | Host 可选   | irqn / irq-priority / it-enable               | cfg.{irqn,irq_priority,it_enable} |
 * | Host 可选   | dma-{tx,rx}-cfg[14]                           | cfg.dma_tx / cfg.dma_rx           |
 * | Client 必选 | reg (从设备 7/10-bit 地址)                    | dev_cfg.address                   |
 * | Client 可选 | clock-frequency / addr-mode / ack-enable      | dev_cfg.{clock_speed_hz,*}        |
 * +-------------+-----------------------------------------------+-----------------------------------+
 */

#include "hal_i2c.h"

#include "compiler_compat.h"
#include "driver/i2c_master.h"
#include "driver/i2c_slave.h"
#include "dt_config_gen.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "status.h"

#ifndef DTC_GEN_I2C_HOST_MAX
#include "soc/soc_caps.h"
#define DTC_GEN_I2C_HOST_MAX SOC_I2C_NUM
#endif
#ifndef DTC_GEN_I2C_MAX_XFER
#define DTC_GEN_I2C_MAX_XFER 512U
#endif

#undef HAL_I2C_HOST_MAX
#define HAL_I2C_HOST_MAX    DTC_GEN_I2C_HOST_MAX
#undef HAL_I2C_MAX_XFER
#define HAL_I2C_MAX_XFER    DTC_GEN_I2C_MAX_XFER
#define ESP_I2C_DEV_CTX_MAX (HAL_I2C_HOST_MAX * 8)

struct esp_i2c_slave_rx_evt
{
	uint32_t len;
	uint8_t	 data[HAL_I2C_MAX_XFER];
};

struct esp_i2c_host_ctx
{
	i2c_master_bus_handle_t master_bus;
	i2c_slave_dev_handle_t	slave_dev;
	QueueHandle_t		slave_rx_q;
	uint32_t		last_rx_len;
	uint8_t			used;
	uint8_t			is_slave;
};

struct esp_i2c_dev_ctx
{
	struct hal_i2c_dev     *dev;
	i2c_master_dev_handle_t master_handle;
	uint8_t			used;
};

static struct esp_i2c_host_ctx s_host_ctx[HAL_I2C_HOST_MAX];
static struct esp_i2c_dev_ctx  s_dev_ctx[ESP_I2C_DEV_CTX_MAX];

static mt_err_t esp_i2c_map_err(esp_err_t err)
{
	if (err == ESP_OK)
		return MINI_OK;
	if (err == ESP_ERR_TIMEOUT)
		return MINI_ERR_TIMEOUT;
	if (err == ESP_ERR_INVALID_ARG)
		return MINI_ERR_INVAL;
	return MINI_ERR_IO;
}

static int esp_i2c_timeout(uint32_t timeout_ms)
{
	return (timeout_ms != 0U) ? (int)timeout_ms : 100;
}

static struct esp_i2c_host_ctx *esp_i2c_host_get(const struct hal_i2c_bus_host *host)
{
	if ((host == NULL) || (host->hw_idx < 0) || (host->hw_idx >= HAL_I2C_HOST_MAX))
		return NULL;
	return &s_host_ctx[host->hw_idx];
}

static struct esp_i2c_dev_ctx *esp_i2c_dev_find(const struct hal_i2c_dev *dev)
{
	if (dev == NULL)
		return NULL;
	for (int i = 0; i < ESP_I2C_DEV_CTX_MAX; i++)
	{
		if (s_dev_ctx[i].used && (s_dev_ctx[i].dev == dev))
			return &s_dev_ctx[i];
	}
	return NULL;
}

static struct esp_i2c_dev_ctx *esp_i2c_dev_claim(struct hal_i2c_dev *dev)
{
	if (dev == NULL)
		return NULL;
	for (int i = 0; i < ESP_I2C_DEV_CTX_MAX; i++)
	{
		if (!s_dev_ctx[i].used)
		{
			MINI_IGNORE_RESULT(mini_mem_set(&s_dev_ctx[i], 0, sizeof(s_dev_ctx[i])));
			s_dev_ctx[i].used = 1U;
			s_dev_ctx[i].dev  = dev;
			return &s_dev_ctx[i];
		}
	}
	return NULL;
}

static bool esp_i2c_slave_on_rx(i2c_slave_dev_handle_t i2c_slave,
				const i2c_slave_rx_done_event_data_t *evt_data, void *arg)
{
	struct esp_i2c_host_ctx	   *hctx = (struct esp_i2c_host_ctx *)arg;
	struct esp_i2c_slave_rx_evt item;
	BaseType_t		    hp = pdFALSE;

	MINI_UNUSED_PARAM(i2c_slave);
	if ((hctx == NULL) || (hctx->slave_rx_q == NULL) || (evt_data == NULL))
		return false;

	item.len = (evt_data->length > HAL_I2C_MAX_XFER) ? HAL_I2C_MAX_XFER : evt_data->length;
	if ((evt_data->buffer != NULL) && (item.len > 0U))
		MINI_IGNORE_RESULT(mini_mem_copy(item.data, evt_data->buffer, item.len));

	(void)xQueueSendFromISR(hctx->slave_rx_q, &item, &hp);
	return hp == pdTRUE;
}

/* -------------------------------------------------------------------------- */
/* Host / Device 生命周期                                                      */
/* -------------------------------------------------------------------------- */

mt_err_t hal_i2c_bus_host_init(struct hal_i2c_bus_host *host, int hw_idx,
			       const struct hal_i2c_bus_config *cfg)
{
	if ((host == NULL) || (cfg == NULL) || (hw_idx < 0) || (hw_idx >= HAL_I2C_HOST_MAX))
		return MINI_ERR_INVAL;

	/* 若同 hw_idx 此前已初始化，先完整释放挂载的从设备与总线句柄 */
	if (s_host_ctx[hw_idx].used != 0U)
	{
		struct hal_i2c_bus_host tmp = *host;
		tmp.hw_idx		    = hw_idx;
		MINI_IGNORE_RESULT(hal_i2c_bus_host_deinit(&tmp));
	}

	MINI_IGNORE_RESULT(mini_mem_set(host, 0, sizeof(*host)));
	host->cfg	= *cfg;
	host->i2c	= cfg->i2c;
	host->hw_idx	= hw_idx;
	host->bus_ready = true;
	return MINI_OK;
}

mt_err_t hal_i2c_bus_host_deinit(struct hal_i2c_bus_host *host)
{
	struct esp_i2c_host_ctx *hctx;

	if (host == NULL)
		return MINI_ERR_INVAL;

	hctx = esp_i2c_host_get(host);
	if ((hctx != NULL) && (hctx->used != 0U))
	{
		for (int i = 0; i < ESP_I2C_DEV_CTX_MAX; i++)
		{
			if ((s_dev_ctx[i].used != 0U) && (s_dev_ctx[i].dev != NULL) &&
			    (s_dev_ctx[i].dev->ctlr != NULL) &&
			    (s_dev_ctx[i].dev->ctlr->hw_idx == host->hw_idx))
			{
				if (s_dev_ctx[i].master_handle != NULL)
					MINI_IGNORE_RESULT(
						i2c_master_bus_rm_device(s_dev_ctx[i].master_handle));
				s_dev_ctx[i].dev->hw_open = 0;
				MINI_IGNORE_RESULT(
					mini_mem_set(&s_dev_ctx[i], 0, sizeof(s_dev_ctx[i])));
			}
		}
		if (hctx->master_bus != NULL)
			MINI_IGNORE_RESULT(i2c_del_master_bus(hctx->master_bus));
		if (hctx->slave_dev != NULL)
			MINI_IGNORE_RESULT(i2c_del_slave_device(hctx->slave_dev));
		if (hctx->slave_rx_q != NULL)
			vQueueDelete(hctx->slave_rx_q);
		MINI_IGNORE_RESULT(mini_mem_set(hctx, 0, sizeof(*hctx)));
	}
	host->hw_inited = false;
	host->bus_ready = false;
	host->ref_count = 0;
	return MINI_OK;
}

mt_err_t hal_i2c_dev_init(struct hal_i2c_dev *pdev, struct hal_i2c_bus_host *host,
			  const struct hal_i2c_device_config *dev_cfg)
{
	if ((pdev == NULL) || (host == NULL) || (dev_cfg == NULL))
		return MINI_ERR_INVAL;

	/* 若同一 pdev 此前仍在 s_dev_ctx 占用槽位，先关闭移除防泄漏 */
	if (esp_i2c_dev_find(pdev) != NULL)
		MINI_IGNORE_RESULT(hal_i2c_dev_hw_close(pdev));

	MINI_IGNORE_RESULT(mini_mem_set(pdev, 0, sizeof(*pdev)));
	pdev->ctlr = host;
	pdev->cfg  = *dev_cfg;
	return MINI_OK;
}

mt_err_t hal_i2c_dev_deinit(struct hal_i2c_dev *pdev)
{
	if (pdev == NULL)
		return MINI_ERR_INVAL;
	if (pdev->hw_open != 0)
		MINI_IGNORE_RESULT(hal_i2c_dev_hw_close(pdev));
	MINI_IGNORE_RESULT(mini_mem_set(pdev, 0, sizeof(*pdev)));
	return MINI_OK;
}

mt_err_t hal_i2c_dev_hw_open(struct hal_i2c_dev *pdev)
{
	struct esp_i2c_host_ctx *hctx;
	esp_err_t		 err;

	if ((pdev == NULL) || (pdev->ctlr == NULL))
		return MINI_ERR_INVAL;
	if (pdev->hw_open != 0)
		return MINI_OK;

	hctx = esp_i2c_host_get(pdev->ctlr);
	if (hctx == NULL)
		return MINI_ERR_INVAL;

	if (pdev->ctlr->cfg.bus_role == HAL_I2C_BUS_ROLE_SLAVE)
	{
		if (!hctx->used)
		{
			i2c_slave_config_t	    scfg;
			i2c_slave_event_callbacks_t scbs;

			hctx->slave_rx_q =
				xQueueCreate(4, sizeof(struct esp_i2c_slave_rx_evt));
			if (hctx->slave_rx_q == NULL)
				return MINI_ERR_NOMEM;

			MINI_IGNORE_RESULT(mini_mem_set(&scfg, 0, sizeof(scfg)));
			scfg.i2c_port		= (i2c_port_num_t)pdev->ctlr->cfg.i2c;
			scfg.sda_io_num		= (gpio_num_t)pdev->ctlr->cfg.sda.pin;
			scfg.scl_io_num		= (gpio_num_t)pdev->ctlr->cfg.scl.pin;
			scfg.clk_source		= I2C_CLK_SRC_DEFAULT;
			scfg.send_buf_depth	= HAL_I2C_MAX_XFER;
			scfg.receive_buf_depth	= HAL_I2C_MAX_XFER;
			scfg.slave_addr =
				(uint16_t)((pdev->cfg.own_address != 0U) ? pdev->cfg.own_address
									 : pdev->cfg.address);
			scfg.addr_bit_len	= I2C_ADDR_BIT_LEN_7;
			scfg.flags.enable_internal_pullup = 1;

			err = i2c_new_slave_device(&scfg, &hctx->slave_dev);
			if (err != ESP_OK)
			{
				vQueueDelete(hctx->slave_rx_q);
				hctx->slave_rx_q = NULL;
				return esp_i2c_map_err(err);
			}

			MINI_IGNORE_RESULT(mini_mem_set(&scbs, 0, sizeof(scbs)));
			scbs.on_receive = esp_i2c_slave_on_rx;
			err = i2c_slave_register_event_callbacks(hctx->slave_dev, &scbs, hctx);
			if (err != ESP_OK)
			{
				MINI_IGNORE_RESULT(i2c_del_slave_device(hctx->slave_dev));
				vQueueDelete(hctx->slave_rx_q);
				MINI_IGNORE_RESULT(mini_mem_set(hctx, 0, sizeof(*hctx)));
				return esp_i2c_map_err(err);
			}

			hctx->used	     = 1U;
			hctx->is_slave	     = 1U;
			pdev->ctlr->hw_inited = true;
		}
		pdev->hw_open = 1;
		return MINI_OK;
	}

	/* Master 模式 */
	if (!hctx->used)
	{
		i2c_master_bus_config_t bus_cfg;

		MINI_IGNORE_RESULT(mini_mem_set(&bus_cfg, 0, sizeof(bus_cfg)));
		bus_cfg.i2c_port		     = (i2c_port_num_t)pdev->ctlr->cfg.i2c;
		bus_cfg.sda_io_num		     = (gpio_num_t)pdev->ctlr->cfg.sda.pin;
		bus_cfg.scl_io_num		     = (gpio_num_t)pdev->ctlr->cfg.scl.pin;
		bus_cfg.clk_source		     = I2C_CLK_SRC_DEFAULT;
		bus_cfg.glitch_ignore_cnt	     = 7;
		bus_cfg.flags.enable_internal_pullup = 1;

		err = i2c_new_master_bus(&bus_cfg, &hctx->master_bus);
		if (err != ESP_OK)
			return esp_i2c_map_err(err);
		hctx->used	     = 1U;
		hctx->is_slave	     = 0U;
		pdev->ctlr->hw_inited = true;
	}

	struct esp_i2c_dev_ctx *dctx = esp_i2c_dev_claim(pdev);
	if (dctx == NULL)
		return MINI_ERR_NOMEM;

	i2c_device_config_t dev_cfg;
	MINI_IGNORE_RESULT(mini_mem_set(&dev_cfg, 0, sizeof(dev_cfg)));
	dev_cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
	dev_cfg.device_address	= (uint16_t)pdev->cfg.address;
	dev_cfg.scl_speed_hz	= (pdev->cfg.clock_speed_hz != 0U) ? pdev->cfg.clock_speed_hz
								   : 100000U;

	err = i2c_master_bus_add_device(hctx->master_bus, &dev_cfg, &dctx->master_handle);
	if (err != ESP_OK)
	{
		MINI_IGNORE_RESULT(mini_mem_set(dctx, 0, sizeof(*dctx)));
		return esp_i2c_map_err(err);
	}

	pdev->hw_open = 1;
	return MINI_OK;
}

mt_err_t hal_i2c_dev_hw_close(struct hal_i2c_dev *pdev)
{
	struct esp_i2c_dev_ctx *dctx;

	if (pdev == NULL)
		return MINI_ERR_INVAL;
	if (pdev->hw_open == 0)
		return MINI_OK;

	dctx = esp_i2c_dev_find(pdev);
	if ((dctx != NULL) && (dctx->master_handle != NULL))
	{
		MINI_IGNORE_RESULT(i2c_master_bus_rm_device(dctx->master_handle));
		MINI_IGNORE_RESULT(mini_mem_set(dctx, 0, sizeof(*dctx)));
	}
	pdev->hw_open = 0;
	return MINI_OK;
}

/* -------------------------------------------------------------------------- */
/* Master 同步收发                                                             */
/* -------------------------------------------------------------------------- */

mt_err_t hal_i2c_write(struct hal_i2c_dev *pdev, const uint8_t *tx, size_t len, uint32_t timeout_ms)
{
	struct esp_i2c_dev_ctx *dctx;

	if ((pdev == NULL) || (tx == NULL) || (len == 0U) || (len > HAL_I2C_MAX_XFER))
		return MINI_ERR_INVAL;
	dctx = esp_i2c_dev_find(pdev);
	if ((dctx == NULL) || (dctx->master_handle == NULL))
		return MINI_ERR_NODEV;
	return esp_i2c_map_err(
		i2c_master_transmit(dctx->master_handle, tx, len, esp_i2c_timeout(timeout_ms)));
}

mt_err_t hal_i2c_read(struct hal_i2c_dev *pdev, uint8_t *rx, size_t len, uint32_t timeout_ms)
{
	struct esp_i2c_dev_ctx *dctx;

	if ((pdev == NULL) || (rx == NULL) || (len == 0U) || (len > HAL_I2C_MAX_XFER))
		return MINI_ERR_INVAL;
	dctx = esp_i2c_dev_find(pdev);
	if ((dctx == NULL) || (dctx->master_handle == NULL))
		return MINI_ERR_NODEV;
	return esp_i2c_map_err(
		i2c_master_receive(dctx->master_handle, rx, len, esp_i2c_timeout(timeout_ms)));
}

mt_err_t hal_i2c_sync(struct hal_i2c_dev *pdev, const uint8_t *tx, uint8_t *rx, size_t len,
		      uint32_t timeout_ms)
{
	struct esp_i2c_dev_ctx *dctx;

	if ((pdev == NULL) || (len == 0U) || (len > HAL_I2C_MAX_XFER) ||
	    ((tx == NULL) && (rx == NULL)))
		return MINI_ERR_INVAL;

	if ((tx != NULL) && (rx == NULL))
		return hal_i2c_write(pdev, tx, len, timeout_ms);
	if ((tx == NULL) && (rx != NULL))
		return hal_i2c_read(pdev, rx, len, timeout_ms);

	dctx = esp_i2c_dev_find(pdev);
	if ((dctx == NULL) || (dctx->master_handle == NULL))
		return MINI_ERR_NODEV;
	return esp_i2c_map_err(i2c_master_transmit_receive(dctx->master_handle, tx, len, rx, len,
							   esp_i2c_timeout(timeout_ms)));
}

/* -------------------------------------------------------------------------- */
/* DMA (ESP-IDF 新 I2C 驱动无独立 DMA 句柄接口)                                */
/* -------------------------------------------------------------------------- */

mt_err_t hal_i2c_dma_write(struct hal_i2c_dev *pdev, const uint8_t *tx, size_t len,
			   uint32_t timeout_ms)
{
	MINI_UNUSED_PARAM(pdev);
	MINI_UNUSED_PARAM(tx);
	MINI_UNUSED_PARAM(len);
	MINI_UNUSED_PARAM(timeout_ms);
	return MINI_ERR_NOTSUPP;
}

mt_err_t hal_i2c_dma_read(struct hal_i2c_dev *pdev, uint8_t *rx, size_t len, uint32_t timeout_ms)
{
	MINI_UNUSED_PARAM(pdev);
	MINI_UNUSED_PARAM(rx);
	MINI_UNUSED_PARAM(len);
	MINI_UNUSED_PARAM(timeout_ms);
	return MINI_ERR_NOTSUPP;
}

mt_err_t hal_i2c_dma_write_then_read(struct hal_i2c_dev *pdev, const uint8_t *tx, uint8_t *rx,
				     size_t len, uint32_t timeout_ms)
{
	MINI_UNUSED_PARAM(pdev);
	MINI_UNUSED_PARAM(tx);
	MINI_UNUSED_PARAM(rx);
	MINI_UNUSED_PARAM(len);
	MINI_UNUSED_PARAM(timeout_ms);
	return MINI_ERR_NOTSUPP;
}

/* -------------------------------------------------------------------------- */
/* Slave 接口 (ESP-IDF driver/i2c_slave.h)                                     */
/* -------------------------------------------------------------------------- */

mt_err_t hal_i2c_slave_queue_tx(struct hal_i2c_dev *pdev, const uint8_t *data, size_t len,
				uint32_t timeout_ms)
{
	struct esp_i2c_host_ctx *hctx;
	uint32_t		 written = 0U;

	if ((pdev == NULL) || (pdev->ctlr == NULL) || (data == NULL) || (len == 0U) ||
	    (len > HAL_I2C_MAX_XFER))
		return MINI_ERR_INVAL;

	hctx = esp_i2c_host_get(pdev->ctlr);
	if ((hctx == NULL) || (hctx->slave_dev == NULL))
		return MINI_ERR_NODEV;

	return esp_i2c_map_err(i2c_slave_write(hctx->slave_dev, data, (uint32_t)len, &written,
					       esp_i2c_timeout(timeout_ms)));
}

mt_err_t hal_i2c_slave_sync(struct hal_i2c_dev *pdev, const uint8_t *tx, uint8_t *rx, size_t len,
			    uint32_t timeout_ms)
{
	struct esp_i2c_host_ctx	   *hctx;
	struct esp_i2c_slave_rx_evt item;

	if ((pdev == NULL) || (pdev->ctlr == NULL) || (len == 0U) || (len > HAL_I2C_MAX_XFER) ||
	    ((tx == NULL) && (rx == NULL)))
		return MINI_ERR_INVAL;

	hctx = esp_i2c_host_get(pdev->ctlr);
	if ((hctx == NULL) || (hctx->slave_dev == NULL))
		return MINI_ERR_NODEV;

	if (tx != NULL)
	{
		mt_err_t ret = hal_i2c_slave_queue_tx(pdev, tx, len, timeout_ms);
		if (ret != MINI_OK)
			return ret;
	}

	if (rx != NULL)
	{
		if (hctx->slave_rx_q == NULL)
			return MINI_ERR_NODEV;
		if (xQueueReceive(hctx->slave_rx_q, &item,
				  pdMS_TO_TICKS((uint32_t)esp_i2c_timeout(timeout_ms))) != pdTRUE)
			return MINI_ERR_TIMEOUT;

		size_t n = (item.len < len) ? (size_t)item.len : len;
		if (n > 0U)
			MINI_IGNORE_RESULT(mini_mem_copy(rx, item.data, n));
		hctx->last_rx_len = (uint32_t)n;
	}

	return MINI_OK;
}

mt_err_t hal_i2c_slave_get_trans_result(struct hal_i2c_dev *pdev, uint8_t *rx_data, size_t rx_cap,
					size_t *trans_len, uint32_t timeout_ms)
{
	struct esp_i2c_host_ctx	   *hctx;
	struct esp_i2c_slave_rx_evt item;

	if ((pdev == NULL) || (pdev->ctlr == NULL) || (trans_len == NULL))
		return MINI_ERR_INVAL;

	hctx = esp_i2c_host_get(pdev->ctlr);
	if ((hctx == NULL) || (hctx->slave_dev == NULL) || (hctx->slave_rx_q == NULL))
		return MINI_ERR_NODEV;

	if (xQueueReceive(hctx->slave_rx_q, &item,
			  pdMS_TO_TICKS((uint32_t)esp_i2c_timeout(timeout_ms))) != pdTRUE)
		return MINI_ERR_TIMEOUT;

	size_t n = (size_t)item.len;
	if ((rx_data != NULL) && (rx_cap > 0U))
	{
		if (n > rx_cap)
			n = rx_cap;
		if (n > 0U)
			MINI_IGNORE_RESULT(mini_mem_copy(rx_data, item.data, n));
	}
	hctx->last_rx_len = (uint32_t)n;
	*trans_len	  = n;
	return MINI_OK;
}
