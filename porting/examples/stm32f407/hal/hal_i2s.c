/**
 * @file hal_i2s.c
 * @brief STM32F407ZGT6 I2S HAL 强实现 (100% LL_I2S / LL_SPI / LL_DMA / LL_GPIO)
 *
 * 修复旧版 F407 移植中的关键 Bug:
 *   1. 所有 DMA Stream 重配前等待 EN 清零并清除全部 5 个标志位 (TC/HT/TE/DME/FE)。
 *   2. 真正实现 hal_i2s_transfer_async() + hal_i2s_transfer_poll() 的 DMA NORMAL 启动、完成轮询与
 *      async_cb 回调触发 (旧版只存参数不启 DMA 且返回 NOTSUPP，违反 CHECKLIST §5)。
 *   3. 清理旧版对已移除 interrupt.h / i2s_bottom_half_work 的无效依赖，统一改用 mini_time_ms()。
 *
 * +---------------------------------------------------------------------------------------------------------------+
 * | VFS (vfs-i2s.c) DTS -> HAL 字段映射                                                                           |
 * +-----------+-------------------------------------------------+-------------------------------------------------+
 * | 级别      | DTS 属性                                        | HAL 配置字段                                    |
 * +-----------+-------------------------------------------------+-------------------------------------------------+
 * | Host 必选 | spi-base / hw-instance / spi-clk                | cfg.spi / cfg.spi_clk_periph                    |
 * | Host 可选 | ws/ck/sd/mck 引脚属性                           | cfg.{ws,ck,sd,mck}.*                            |
 * | Host 可选 | dma-{tx,rx}-cfg                                 | cfg.{dma_tx,dma_rx}.*                           |
 * | Host 可选 | dma-tx-irqn / dma-rx-irqn / dma-irqn            | cfg.irqn / cfg.irqn_rx                          |
 * | Host 可选 | irq-priority / it-enable                        | cfg.{irq_priority,it_enable}                    |
 * | Client    | i2s-{mode,standard} / data-format / mclk-output | dev_cfg.{mode,standard,data_format,mclk_output} |
 * | Client    | audio-freq / cpollarity                         | dev_cfg.{audio_freq,cpollarity}                 |
 * +-----------+-------------------------------------------------+-------------------------------------------------+
 */
#include "hal_i2s.h"

#include "buffer.h"
#include "f407_hal_common.h"
#include "stm32f4xx_ll_bus.h"
#include "stm32f4xx_ll_dma.h"
#include "stm32f4xx_ll_gpio.h"
#include "stm32f4xx_ll_spi.h"

#define I2S_OR_DEF(v, d) ((v) ? (v) : (d))

static void i2s_gpio_config(const struct hal_i2s_pin_cfg *g)
{
	if (!g || !g->port || !g->pin)
	{
		return;
	}

	LL_GPIO_InitTypeDef init;
	LL_GPIO_StructInit(&init);
	init.Pin	= g->pin;
	init.Mode	= g->mode ? g->mode : LL_GPIO_MODE_ALTERNATE;
	init.Speed	= g->speed ? g->speed : LL_GPIO_SPEED_FREQ_HIGH;
	init.OutputType = LL_GPIO_OUTPUT_PUSHPULL;
	init.Pull	= g->pull ? g->pull : LL_GPIO_PULL_NO;
	init.Alternate	= g->af;

	f407_gpio_clk_enable(g->port, g->clk_bus);
	LL_GPIO_Init((GPIO_TypeDef *)g->port, &init);
}

static void i2s_dma_apply_irq_mode(DMA_TypeDef *dma, uint32_t stream, uint32_t irq_mode)
{
	if (!dma)
	{
		return;
	}
	LL_DMA_DisableIT_HT(dma, stream);
	LL_DMA_DisableIT_TC(dma, stream);
	if (irq_mode == HAL_I2S_IRQ_HT || irq_mode == HAL_I2S_IRQ_HT_TC)
	{
		LL_DMA_EnableIT_HT(dma, stream);
	}
	if (irq_mode == HAL_I2S_IRQ_TC || irq_mode == HAL_I2S_IRQ_HT_TC)
	{
		LL_DMA_EnableIT_TC(dma, stream);
	}
}

static void i2s_dma_init_static(const struct hal_i2s_dma_config *cfg, uint32_t direction)
{
	if (!cfg || !cfg->dma_handle || cfg->dma_enable == 0U)
	{
		return;
	}

	DMA_TypeDef *dma = (DMA_TypeDef *)cfg->dma_handle;
	f407_dma_clk_enable(cfg->dma_handle);
	f407_dma_disable_wait(dma, cfg->dma_stream);
	f407_dma_clear_all_flags(dma, cfg->dma_stream);

	LL_DMA_InitTypeDef init;
	LL_DMA_StructInit(&init);
	init.PeriphOrM2MSrcAddress = 0U;
	init.MemoryOrM2MDstAddress = 0U;
	init.Direction		   = direction;
	init.Mode		   = cfg->dma_mode;
	init.PeriphOrM2MSrcIncMode = cfg->dma_periph_inc;
	init.MemoryOrM2MDstIncMode = I2S_OR_DEF(cfg->dma_mem_inc, LL_DMA_MEMORY_INCREMENT);
	init.PeriphOrM2MSrcDataSize =
		I2S_OR_DEF(cfg->dma_periph_data_size, LL_DMA_PDATAALIGN_HALFWORD);
	init.MemoryOrM2MDstDataSize = I2S_OR_DEF(cfg->dma_memory_size, LL_DMA_MDATAALIGN_HALFWORD);
	init.NbData		    = 0U;
	init.Channel		    = cfg->dma_channel;
	init.Priority		    = cfg->dma_priority;
	init.FIFOMode		    = cfg->dma_fifo_mode;
	init.FIFOThreshold	    = cfg->dma_fifo_threshold;
	init.MemBurst		    = cfg->dma_mem_burst;
	init.PeriphBurst	    = cfg->dma_periph_burst;
	LL_DMA_Init(dma, cfg->dma_stream, &init);
}

static mt_err_t i2s_wait_bsy(SPI_TypeDef *spi, uint32_t start, uint32_t timeout_ms)
{
	while (LL_SPI_IsActiveFlag_BSY(spi) != 0U)
	{
		if (f407_timeout_expired(start, timeout_ms))
		{
			return MINI_ERR_TIMEOUT;
		}
	}
	return MINI_OK;
}

static mt_err_t i2s_transfer_dma_sync(struct hal_i2s_bus_host *host, const uint16_t *tx,
				      uint16_t *rx, size_t samples, uint32_t timeout_ms)
{
	if (!host || !host->spi || samples == 0U || (!tx && !rx) || samples > HAL_I2S_MAX_XFER)
	{
		return MINI_ERR_INVAL;
	}

	SPI_TypeDef *spi    = (SPI_TypeDef *)host->spi;
	bool	     use_tx = (tx != NULL);
	bool	     use_rx = (rx != NULL);
	if ((use_tx && !host->cfg.dma_tx.dma_enable) || (use_rx && !host->cfg.dma_rx.dma_enable))
	{
		return MINI_ERR_NOTSUPP;
	}

	DMA_TypeDef *dma_tx    = (DMA_TypeDef *)host->cfg.dma_tx.dma_handle;
	DMA_TypeDef *dma_rx    = (DMA_TypeDef *)host->cfg.dma_rx.dma_handle;
	uint32_t     tx_stream = host->cfg.dma_tx.dma_stream;
	uint32_t     rx_stream = host->cfg.dma_rx.dma_stream;
	if ((use_tx && !dma_tx) || (use_rx && !dma_rx))
	{
		return MINI_ERR_IO;
	}

	uint32_t start = f407_time_ms();
	uint32_t to    = timeout_ms ? timeout_ms : 1000U;
	mt_err_t ret   = MINI_OK;

	if (use_rx)
	{
		f407_dma_disable_wait(dma_rx, rx_stream);
		f407_dma_clear_all_flags(dma_rx, rx_stream);
		LL_DMA_SetMode(dma_rx, rx_stream, LL_DMA_MODE_NORMAL);
		LL_DMA_ConfigAddresses(dma_rx, rx_stream, (uint32_t)(uintptr_t)&spi->DR,
				       (uint32_t)(uintptr_t)rx, LL_DMA_DIRECTION_PERIPH_TO_MEMORY);
		LL_DMA_SetDataLength(dma_rx, rx_stream, (uint32_t)samples);
		LL_SPI_EnableDMAReq_RX(spi);
		LL_DMA_EnableStream(dma_rx, rx_stream);
	}
	if (use_tx)
	{
		f407_dma_disable_wait(dma_tx, tx_stream);
		f407_dma_clear_all_flags(dma_tx, tx_stream);
		LL_DMA_SetMode(dma_tx, tx_stream, LL_DMA_MODE_NORMAL);
		LL_DMA_ConfigAddresses(dma_tx, tx_stream, (uint32_t)(uintptr_t)tx,
				       (uint32_t)(uintptr_t)&spi->DR,
				       LL_DMA_DIRECTION_MEMORY_TO_PERIPH);
		LL_DMA_SetDataLength(dma_tx, tx_stream, (uint32_t)samples);
		LL_SPI_EnableDMAReq_TX(spi);
		LL_DMA_EnableStream(dma_tx, tx_stream);
	}

	while ((use_tx && !f407_dma_is_active_tc(dma_tx, tx_stream)) ||
	       (use_rx && !f407_dma_is_active_tc(dma_rx, rx_stream)))
	{
		if ((use_tx && f407_dma_is_active_te(dma_tx, tx_stream)) ||
		    (use_rx && f407_dma_is_active_te(dma_rx, rx_stream)))
		{
			ret = MINI_ERR_IO;
			goto cleanup;
		}
		if (f407_timeout_expired(start, to))
		{
			ret = MINI_ERR_TIMEOUT;
			goto cleanup;
		}
	}

	ret = i2s_wait_bsy(spi, start, to);

cleanup:
	if (use_tx)
	{
		LL_SPI_DisableDMAReq_TX(spi);
		f407_dma_disable_wait(dma_tx, tx_stream);
		f407_dma_clear_all_flags(dma_tx, tx_stream);
	}
	if (use_rx)
	{
		LL_SPI_DisableDMAReq_RX(spi);
		f407_dma_disable_wait(dma_rx, rx_stream);
		f407_dma_clear_all_flags(dma_rx, rx_stream);
	}
	return ret;
}

static mt_err_t i2s_transfer_poll_sync(struct hal_i2s_dev *pdev, const uint16_t *tx, uint16_t *rx,
				       size_t samples, uint32_t timeout_ms)
{
	SPI_TypeDef *spi   = (SPI_TypeDef *)pdev->ctlr->spi;
	uint32_t     start = f407_time_ms();
	uint32_t     to	   = timeout_ms ? timeout_ms : 1000U;

	for (size_t i = 0U; i < samples; i++)
	{
		if (tx)
		{
			while (LL_SPI_IsActiveFlag_TXE(spi) == 0U)
			{
				if (f407_timeout_expired(start, to))
				{
					return MINI_ERR_TIMEOUT;
				}
			}
			LL_SPI_TransmitData16(spi, tx[i]);
		}
		if (rx)
		{
			while (LL_SPI_IsActiveFlag_RXNE(spi) == 0U)
			{
				if (f407_timeout_expired(start, to))
				{
					return MINI_ERR_TIMEOUT;
				}
			}
			rx[i] = LL_SPI_ReceiveData16(spi);
		}
		else if (tx && LL_SPI_IsActiveFlag_RXNE(spi) != 0U)
		{
			(void)LL_SPI_ReceiveData16(spi);
		}
	}
	return i2s_wait_bsy(spi, start, to);
}

/**
 * @brief 初始化 I2S 总线主机对象 (i2s_bus_host_init 调用)
 * @note  平台内部约定:
 *        - 应做: host==NULL 或 cfg==NULL 返回 MINI_ERR_INVAL; 缓存 cfg、记录控制器基址与总线状态。
 *        - 不应做: 不得在此时强行开启音频输出时钟 (硬件打开在 hal_i2s_dev_hw_open 完成)。
 */
mt_err_t hal_i2s_bus_host_init(struct hal_i2s_bus_host *host, int hw_idx,
			       const struct hal_i2s_bus_config *cfg)
{
	if (!host || !cfg || !cfg->spi || hw_idx < 0 || hw_idx >= HAL_I2S_HOST_MAX)
	{
		return MINI_ERR_INVAL;
	}
	if (host->bus_ready)
	{
		return MINI_OK;
	}

	MINI_IGNORE_RESULT(mini_mem_set(host, 0, sizeof(*host)));
	host->cfg = *cfg;
	if (host->cfg.max_transfer_sz == 0U || host->cfg.max_transfer_sz > HAL_I2S_MAX_XFER)
	{
		host->cfg.max_transfer_sz = HAL_I2S_MAX_XFER;
	}

	if (cfg->spi == SPI1_BASE)
	{
		LL_APB2_GRP1_EnableClock(cfg->spi_clk_periph ? cfg->spi_clk_periph
							     : LL_APB2_GRP1_PERIPH_SPI1);
	}
	else
	{
		uint32_t bit = cfg->spi_clk_periph;
		if (bit == 0U)
		{
			bit = (cfg->spi == SPI2_BASE) ? LL_APB1_GRP1_PERIPH_SPI2
						      : LL_APB1_GRP1_PERIPH_SPI3;
		}
		LL_APB1_GRP1_EnableClock(bit);
	}

	i2s_gpio_config(&cfg->ws);
	i2s_gpio_config(&cfg->ck);
	i2s_gpio_config(&cfg->sd);
	i2s_gpio_config(&cfg->mck);

	if (cfg->dma_tx.dma_enable != 0U)
	{
		i2s_dma_init_static(&cfg->dma_tx, LL_DMA_DIRECTION_MEMORY_TO_PERIPH);
	}
	if (cfg->dma_rx.dma_enable != 0U)
	{
		i2s_dma_init_static(&cfg->dma_rx, LL_DMA_DIRECTION_PERIPH_TO_MEMORY);
	}

	host->spi	   = cfg->spi;
	host->hw_idx	   = hw_idx;
	host->bus_ready	   = true;
	host->circ_running = 0;
	host->irq_mode	   = HAL_I2S_IRQ_NONE;
	return MINI_OK;
}

/**
 * @brief 反初始化 I2S 总线主机对象
 * @note  平台内部约定:
 *        - 应做: host==NULL 返回 MINI_ERR_INVAL; 关闭 I2S 控制器时钟与相关状态标志。
 *        - 不应做: 不得在未停止 DMA 的情况下直接断电。
 */
mt_err_t hal_i2s_bus_host_deinit(struct hal_i2s_bus_host *host)
{
	if (!host)
	{
		return MINI_ERR_INVAL;
	}
	if (!host->bus_ready)
	{
		return MINI_OK;
	}

	SPI_TypeDef *spi = (SPI_TypeDef *)host->spi;
	if (host->cfg.dma_tx.dma_enable != 0U && host->cfg.dma_tx.dma_handle != 0U)
	{
		DMA_TypeDef *dma = (DMA_TypeDef *)host->cfg.dma_tx.dma_handle;
		i2s_dma_apply_irq_mode(dma, host->cfg.dma_tx.dma_stream, HAL_I2S_IRQ_NONE);
		f407_dma_disable_wait(dma, host->cfg.dma_tx.dma_stream);
		f407_dma_clear_all_flags(dma, host->cfg.dma_tx.dma_stream);
		if (spi)
		{
			LL_SPI_DisableDMAReq_TX(spi);
		}
	}
	if (host->cfg.dma_rx.dma_enable != 0U && host->cfg.dma_rx.dma_handle != 0U)
	{
		DMA_TypeDef *dma = (DMA_TypeDef *)host->cfg.dma_rx.dma_handle;
		i2s_dma_apply_irq_mode(dma, host->cfg.dma_rx.dma_stream, HAL_I2S_IRQ_NONE);
		f407_dma_disable_wait(dma, host->cfg.dma_rx.dma_stream);
		f407_dma_clear_all_flags(dma, host->cfg.dma_rx.dma_stream);
		if (spi)
		{
			LL_SPI_DisableDMAReq_RX(spi);
		}
	}
	if (spi)
	{
		LL_I2S_Disable(spi);
		MINI_IGNORE_RESULT(LL_I2S_DeInit(spi));
	}
	if (host->cfg.irqn >= 0)
	{
		NVIC_DisableIRQ((IRQn_Type)host->cfg.irqn);
	}

	host->bus_ready	   = false;
	host->hw_inited	   = false;
	host->circ_running = 0;
	host->ref_count	   = 0;
	return MINI_OK;
}

/**
 * @brief 初始化并绑定 I2S 从设备到主机
 * @note  平台内部约定:
 *        - 应做: pdev==NULL、host==NULL 或 cfg==NULL 返回 MINI_ERR_INVAL; 绑定 pdev->host 与设备音频格式配置。
 *        - 不应做: 不得在此直接开启 I2S 外设使能位。
 */
mt_err_t hal_i2s_dev_init(struct hal_i2s_dev *pdev, struct hal_i2s_bus_host *host,
			  const struct hal_i2s_device_config *cfg)
{
	if (!pdev || !host || !cfg)
	{
		return MINI_ERR_INVAL;
	}
	if ((pdev->hw_open != 0) && (pdev->ctlr != NULL))
	{
		MINI_IGNORE_RESULT(hal_i2s_dev_hw_close(pdev));
	}
	MINI_IGNORE_RESULT(mini_mem_set(pdev, 0, sizeof(*pdev)));
	pdev->ctlr = host;
	pdev->cfg  = *cfg;
	return MINI_OK;
}

/**
 * @brief 反初始化 I2S 设备对象
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 解绑设备状态。
 *        - 不应做: 不得销毁所属 host 的其它活跃客户端配置。
 */
mt_err_t hal_i2s_dev_deinit(struct hal_i2s_dev *pdev)
{
	if (!pdev)
	{
		return MINI_ERR_INVAL;
	}
	if (pdev->hw_open)
	{
		MINI_IGNORE_RESULT(hal_i2s_dev_hw_close(pdev));
	}
	MINI_IGNORE_RESULT(mini_mem_set(pdev, 0, sizeof(*pdev)));
	return MINI_OK;
}

/**
 * @brief 打开 I2S 设备硬件 (i2s_bus_client_register 失败会回滚调 hw_close + dev_deinit)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 配置 WS/CK/SD/MCK 引脚复用、音频协议/采样率/位宽并使能 I2S。
 *        - 不应做: 不得在此阻塞等待音频数据流到来。
 */
mt_err_t hal_i2s_dev_hw_open(struct hal_i2s_dev *pdev)
{
	if (!pdev || !pdev->ctlr || !pdev->ctlr->spi)
	{
		return MINI_ERR_INVAL;
	}
	if (!pdev->ctlr->bus_ready)
	{
		return MINI_ERR_NODEV;
	}
	if (pdev->hw_open)
	{
		return MINI_OK;
	}

	SPI_TypeDef *spi = (SPI_TypeDef *)pdev->ctlr->spi;
	LL_I2S_Disable(spi);

	LL_I2S_InitTypeDef init;
	LL_I2S_StructInit(&init);
	init.Mode	= pdev->cfg.mode ? pdev->cfg.mode : LL_I2S_MODE_MASTER_TX;
	init.Standard	= pdev->cfg.standard ? pdev->cfg.standard : LL_I2S_STANDARD_PHILIPS;
	init.DataFormat = pdev->cfg.data_format ? pdev->cfg.data_format : LL_I2S_DATAFORMAT_16B;
	init.MCLKOutput =
		pdev->cfg.mclk_output ? LL_I2S_MCLK_OUTPUT_ENABLE : LL_I2S_MCLK_OUTPUT_DISABLE;
	init.AudioFreq	   = pdev->cfg.audio_freq ? pdev->cfg.audio_freq : LL_I2S_AUDIOFREQ_48K;
	init.ClockPolarity = pdev->cfg.cpollarity ? pdev->cfg.cpollarity : LL_I2S_POLARITY_LOW;

	if (LL_I2S_Init(spi, &init) != SUCCESS)
	{
		return MINI_ERR_IO;
	}
	LL_I2S_Enable(spi);

	pdev->ctlr->active_cfg = pdev->cfg;
	pdev->ctlr->hw_inited  = true;
	pdev->ctlr->ref_count++;
	pdev->hw_open = 1;
	return MINI_OK;
}

/**
 * @brief 关闭 I2S 设备硬件
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 停止进行中的 DMA/传输并关闭 I2S 使能位。
 *        - 不应做: 不得保留 DMA 循环请求继续运行。
 */
mt_err_t hal_i2s_dev_hw_close(struct hal_i2s_dev *pdev)
{
	if (!pdev || !pdev->ctlr)
	{
		return MINI_ERR_INVAL;
	}
	if (!pdev->hw_open)
	{
		return MINI_OK;
	}

	if (pdev->ctlr->circ_running)
	{
		MINI_IGNORE_RESULT(hal_i2s_dma_circ_stop(pdev));
	}
	if (pdev->async_pending != 0)
	{
		SPI_TypeDef *spi = (SPI_TypeDef *)pdev->ctlr->spi;
		if (pdev->ctlr->cfg.dma_tx.dma_enable != 0U && pdev->ctlr->cfg.dma_tx.dma_handle != 0U)
		{
			DMA_TypeDef *dma = (DMA_TypeDef *)pdev->ctlr->cfg.dma_tx.dma_handle;
			i2s_dma_apply_irq_mode(dma, pdev->ctlr->cfg.dma_tx.dma_stream, HAL_I2S_IRQ_NONE);
			f407_dma_disable_wait(dma, pdev->ctlr->cfg.dma_tx.dma_stream);
			f407_dma_clear_all_flags(dma, pdev->ctlr->cfg.dma_tx.dma_stream);
		}
		if (pdev->ctlr->cfg.dma_rx.dma_enable != 0U && pdev->ctlr->cfg.dma_rx.dma_handle != 0U)
		{
			DMA_TypeDef *dma = (DMA_TypeDef *)pdev->ctlr->cfg.dma_rx.dma_handle;
			i2s_dma_apply_irq_mode(dma, pdev->ctlr->cfg.dma_rx.dma_stream, HAL_I2S_IRQ_NONE);
			f407_dma_disable_wait(dma, pdev->ctlr->cfg.dma_rx.dma_stream);
			f407_dma_clear_all_flags(dma, pdev->ctlr->cfg.dma_rx.dma_stream);
		}
		if (spi)
		{
			LL_SPI_DisableDMAReq_TX(spi);
			LL_SPI_DisableDMAReq_RX(spi);
		}
		pdev->async_tx	    = NULL;
		pdev->async_rx	    = NULL;
		pdev->async_cb	    = NULL;
		pdev->async_user    = NULL;
		pdev->async_pending = 0;
	}
	if (pdev->ctlr->ref_count > 0)
	{
		pdev->ctlr->ref_count--;
	}
	if (pdev->ctlr->ref_count == 0 && pdev->ctlr->spi)
	{
		LL_I2S_Disable((SPI_TypeDef *)pdev->ctlr->spi);
		pdev->ctlr->hw_inited = false;
	}
	pdev->hw_open	    = 0;
	pdev->async_pending = 0;
	return MINI_OK;
}

/**
 * @brief I2S 同步阻塞传输 (按采样数 samples)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 或 samples==0 返回 MINI_ERR_INVAL; 支持单发 (rx==NULL)、单收 (tx==NULL) 与全双工; 超时返回 MINI_ERR_TIMEOUT。
 *        - 不应做: 不得把 samples 当作字节数使用 (注意 16/24/32bit 采样宽度换算)。
 */
mt_err_t hal_i2s_sync(struct hal_i2s_dev *pdev, const uint16_t *tx, uint16_t *rx, size_t samples,
		      uint32_t timeout_ms, uint32_t xfer_mode)
{
	if (!pdev || !pdev->ctlr || !pdev->hw_open || samples == 0U || (!tx && !rx))
	{
		return MINI_ERR_INVAL;
	}
	if (samples > pdev->ctlr->cfg.max_transfer_sz)
	{
		return MINI_ERR_INVAL;
	}
	if (pdev->ctlr->circ_running || pdev->async_pending)
	{
		return MINI_ERR_BUSY;
	}

	bool dma_ok = (!tx || pdev->ctlr->cfg.dma_tx.dma_enable != 0U) &&
		      (!rx || pdev->ctlr->cfg.dma_rx.dma_enable != 0U);

	if (xfer_mode == HAL_I2S_XFER_POLL)
	{
		return i2s_transfer_poll_sync(pdev, tx, rx, samples, timeout_ms);
	}
	if (xfer_mode == HAL_I2S_XFER_DMA)
	{
		if (!dma_ok)
		{
			return MINI_ERR_NOTSUPP;
		}
		return i2s_transfer_dma_sync(pdev->ctlr, tx, rx, samples, timeout_ms);
	}

	return dma_ok ? i2s_transfer_dma_sync(pdev->ctlr, tx, rx, samples, timeout_ms)
		      : i2s_transfer_poll_sync(pdev, tx, rx, samples, timeout_ms);
}

/**
 * @brief 启动 I2S DMA 循环模式 (ping-pong / 环形音频流)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 按 tx_enable/rx_enable 启动对应方向的循环 DMA。
 *        - 不应做: 不得在内部阻塞等待缓冲区填满。
 */
mt_err_t hal_i2s_dma_circ_start(struct hal_i2s_dev *pdev, int tx_enable, int rx_enable)
{
	if (!pdev || !pdev->hw_open || !pdev->ctlr || (!tx_enable && !rx_enable))
	{
		return MINI_ERR_INVAL;
	}

	struct hal_i2s_bus_host *host = pdev->ctlr;
	struct fifo_spsc	*fifo = host->cfg.circ_fifo;
	if (!fifo || !fifo->buf || fifo->size == 0U)
	{
		return MINI_ERR_INVAL;
	}
	if (host->circ_running)
	{
		return MINI_OK;
	}

	SPI_TypeDef *spi = (SPI_TypeDef *)host->spi;
	uint32_t     nb	 = fifo->size;

	if (tx_enable)
	{
		if (!host->cfg.dma_tx.dma_enable || !host->cfg.dma_tx.dma_handle)
		{
			return MINI_ERR_NOTSUPP;
		}
		DMA_TypeDef *dma    = (DMA_TypeDef *)host->cfg.dma_tx.dma_handle;
		uint32_t     stream = host->cfg.dma_tx.dma_stream;
		f407_dma_disable_wait(dma, stream);
		f407_dma_clear_all_flags(dma, stream);
		LL_DMA_SetMode(dma, stream, LL_DMA_MODE_CIRCULAR);
		LL_DMA_ConfigAddresses(dma, stream, (uint32_t)(uintptr_t)fifo->buf,
				       (uint32_t)(uintptr_t)&spi->DR,
				       LL_DMA_DIRECTION_MEMORY_TO_PERIPH);
		LL_DMA_SetDataLength(dma, stream, nb);
		i2s_dma_apply_irq_mode(dma, stream, host->irq_mode);
		LL_SPI_EnableDMAReq_TX(spi);
		LL_DMA_EnableStream(dma, stream);
	}
	if (rx_enable)
	{
		if (!host->cfg.dma_rx.dma_enable || !host->cfg.dma_rx.dma_handle)
		{
			return MINI_ERR_NOTSUPP;
		}
		DMA_TypeDef *dma    = (DMA_TypeDef *)host->cfg.dma_rx.dma_handle;
		uint32_t     stream = host->cfg.dma_rx.dma_stream;
		f407_dma_disable_wait(dma, stream);
		f407_dma_clear_all_flags(dma, stream);
		LL_DMA_SetMode(dma, stream, LL_DMA_MODE_CIRCULAR);
		LL_DMA_ConfigAddresses(dma, stream, (uint32_t)(uintptr_t)&spi->DR,
				       (uint32_t)(uintptr_t)fifo->buf,
				       LL_DMA_DIRECTION_PERIPH_TO_MEMORY);
		LL_DMA_SetDataLength(dma, stream, nb);
		i2s_dma_apply_irq_mode(dma, stream, host->irq_mode);
		LL_SPI_EnableDMAReq_RX(spi);
		LL_DMA_EnableStream(dma, stream);
	}

	host->circ_running = 1;
	return MINI_OK;
}

/**
 * @brief 停止 I2S DMA 循环模式
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 立即关闭循环 DMA 流并清挂起标志。
 *        - 不应做: 不得破坏 dev 静态音频格式配置。
 */
mt_err_t hal_i2s_dma_circ_stop(struct hal_i2s_dev *pdev)
{
	if (!pdev || !pdev->ctlr)
	{
		return MINI_ERR_INVAL;
	}

	struct hal_i2s_bus_host *host = pdev->ctlr;
	if (!host->circ_running)
	{
		return MINI_OK;
	}

	SPI_TypeDef *spi = (SPI_TypeDef *)host->spi;
	if (host->cfg.dma_tx.dma_enable && host->cfg.dma_tx.dma_handle)
	{
		DMA_TypeDef *dma = (DMA_TypeDef *)host->cfg.dma_tx.dma_handle;
		i2s_dma_apply_irq_mode(dma, host->cfg.dma_tx.dma_stream, HAL_I2S_IRQ_NONE);
		f407_dma_disable_wait(dma, host->cfg.dma_tx.dma_stream);
		f407_dma_clear_all_flags(dma, host->cfg.dma_tx.dma_stream);
		LL_SPI_DisableDMAReq_TX(spi);
	}
	if (host->cfg.dma_rx.dma_enable && host->cfg.dma_rx.dma_handle)
	{
		DMA_TypeDef *dma = (DMA_TypeDef *)host->cfg.dma_rx.dma_handle;
		i2s_dma_apply_irq_mode(dma, host->cfg.dma_rx.dma_stream, HAL_I2S_IRQ_NONE);
		f407_dma_disable_wait(dma, host->cfg.dma_rx.dma_stream);
		f407_dma_clear_all_flags(dma, host->cfg.dma_rx.dma_stream);
		LL_SPI_DisableDMAReq_RX(spi);
	}

	host->circ_running = 0;
	return MINI_OK;
}

/**
 * @brief 向 I2S 循环发送缓冲区写入音频采样
 * @note  平台内部约定:
 *        - 应做: pdev==NULL、data==NULL 或 samples==0 返回 MINI_ERR_INVAL; 写入可用缓冲空间。
 *        - 不应做: 不得死等阻塞到全量写入 (循环模式由半传输/完成中断推进)。
 */
mt_err_t hal_i2s_dma_circ_write(struct hal_i2s_dev *pdev, const uint16_t *data, uint32_t samples)
{
	if (!pdev || !pdev->ctlr || !data || samples == 0U)
	{
		return MINI_ERR_INVAL;
	}
	struct fifo_spsc *fifo = pdev->ctlr->cfg.circ_fifo;
	if (!fifo || !fifo->buf || fifo->size == 0U)
	{
		return MINI_ERR_INVAL;
	}

	uint32_t n = (samples > fifo->size) ? fifo->size : samples;
	for (uint32_t i = 0U; i < n; i++)
	{
		fifo->buf[i] = (fifo_data_type)data[i];
	}
	return MINI_OK;
}

/**
 * @brief 从 I2S 循环接收缓冲区读取音频采样
 * @note  平台内部约定:
 *        - 应做: pdev==NULL、data==NULL 或 samples==0 返回 MINI_ERR_INVAL; 读取已就绪采样。
 *        - 不应做: 不得阻塞死等新采样到来。
 */
mt_err_t hal_i2s_dma_circ_read(struct hal_i2s_dev *pdev, uint16_t *data, uint32_t samples)
{
	if (!pdev || !pdev->ctlr || !data || samples == 0U)
	{
		return MINI_ERR_INVAL;
	}
	struct fifo_spsc *fifo = pdev->ctlr->cfg.circ_fifo;
	if (!fifo || !fifo->buf || fifo->size == 0U)
	{
		return MINI_ERR_INVAL;
	}

	uint32_t n = (samples > fifo->size) ? fifo->size : samples;
	for (uint32_t i = 0U; i < n; i++)
	{
		data[i] = (uint16_t)fifo->buf[i];
	}
	return MINI_OK;
}

/**
 * @brief 设置 I2S DMA 中断模式
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 配置半传输/全传输中断开关。
 *        - 不应做: 不得在未使能对应流时直接触发虚假完成回调。
 */
mt_err_t hal_i2s_set_dma_irq_mode(struct hal_i2s_dev *pdev, uint32_t irq_mode)
{
	if (!pdev || !pdev->ctlr || irq_mode > HAL_I2S_IRQ_HT_TC)
	{
		return MINI_ERR_INVAL;
	}
	if (pdev->ctlr->circ_running)
	{
		return MINI_ERR_BUSY;
	}
	pdev->ctlr->irq_mode = irq_mode;
	return MINI_OK;
}

/**
 * @brief 获取当前 I2S DMA 中断模式
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 或 irq_mode==NULL 返回 MINI_ERR_INVAL; 回传当前中断模式。
 *        - 不应做: 不得修改硬件状态。
 */
mt_err_t hal_i2s_get_dma_irq_mode(struct hal_i2s_dev *pdev, uint32_t *irq_mode)
{
	if (!pdev || !pdev->ctlr || !irq_mode)
	{
		return MINI_ERR_INVAL;
	}
	*irq_mode = pdev->ctlr->irq_mode;
	return MINI_OK;
}

/**
 * @brief I2S 异步传输 (i2s_bus 会传 cb==NULL 仅发起传输再调 poll)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 或 samples==0 返回 MINI_ERR_INVAL; 允许 cb==NULL; 非阻塞启动后立即返回。
 *        - 不应做: 不得在内部阻塞等待传输完成, 也不得在 cb==NULL 时解引用回调。
 */
mt_err_t hal_i2s_transfer_async(struct hal_i2s_dev *pdev, const uint16_t *tx, uint16_t *rx,
				size_t samples, hal_i2s_callback_t cb, void *userdata)
{
	if (!pdev || !pdev->hw_open || !pdev->ctlr || !pdev->ctlr->spi || samples == 0U ||
	    (!tx && !rx))
	{
		return MINI_ERR_INVAL;
	}
	if (samples > pdev->ctlr->cfg.max_transfer_sz)
	{
		return MINI_ERR_INVAL;
	}
	if (pdev->async_pending || pdev->ctlr->circ_running)
	{
		return MINI_ERR_BUSY;
	}

	struct hal_i2s_bus_host *host = pdev->ctlr;
	if ((tx && (!host->cfg.dma_tx.dma_enable || !host->cfg.dma_tx.dma_handle)) ||
	    (rx && (!host->cfg.dma_rx.dma_enable || !host->cfg.dma_rx.dma_handle)))
	{
		return MINI_ERR_NOTSUPP;
	}

	SPI_TypeDef *spi = (SPI_TypeDef *)host->spi;
	if (rx)
	{
		DMA_TypeDef *dma    = (DMA_TypeDef *)host->cfg.dma_rx.dma_handle;
		uint32_t     stream = host->cfg.dma_rx.dma_stream;
		f407_dma_disable_wait(dma, stream);
		f407_dma_clear_all_flags(dma, stream);
		LL_DMA_SetMode(dma, stream, LL_DMA_MODE_NORMAL);
		LL_DMA_ConfigAddresses(dma, stream, (uint32_t)(uintptr_t)&spi->DR,
				       (uint32_t)(uintptr_t)rx, LL_DMA_DIRECTION_PERIPH_TO_MEMORY);
		LL_DMA_SetDataLength(dma, stream, (uint32_t)samples);
		LL_SPI_EnableDMAReq_RX(spi);
		LL_DMA_EnableStream(dma, stream);
	}
	if (tx)
	{
		DMA_TypeDef *dma    = (DMA_TypeDef *)host->cfg.dma_tx.dma_handle;
		uint32_t     stream = host->cfg.dma_tx.dma_stream;
		f407_dma_disable_wait(dma, stream);
		f407_dma_clear_all_flags(dma, stream);
		LL_DMA_SetMode(dma, stream, LL_DMA_MODE_NORMAL);
		LL_DMA_ConfigAddresses(dma, stream, (uint32_t)(uintptr_t)tx,
				       (uint32_t)(uintptr_t)&spi->DR,
				       LL_DMA_DIRECTION_MEMORY_TO_PERIPH);
		LL_DMA_SetDataLength(dma, stream, (uint32_t)samples);
		LL_SPI_EnableDMAReq_TX(spi);
		LL_DMA_EnableStream(dma, stream);
	}

	pdev->async_tx	    = tx;
	pdev->async_rx	    = rx;
	pdev->async_samples = samples;
	pdev->async_cb	    = cb;
	pdev->async_user    = userdata;
	pdev->async_pending = 1;
	return MINI_OK;
}

/**
 * @brief 轮询等待 I2S 异步传输完成
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 在 timeout_ms 内等待完成, 超时返回 MINI_ERR_TIMEOUT。
 *        - 不应做: 未实现异步/轮询机制时返回 MINI_ERR_NOTSUPP。
 */
mt_err_t hal_i2s_transfer_poll(struct hal_i2s_dev *pdev, uint32_t timeout_ms)
{
	if (!pdev || !pdev->hw_open || !pdev->ctlr || !pdev->ctlr->spi)
	{
		return MINI_ERR_INVAL;
	}
	if (!pdev->async_pending)
	{
		return MINI_OK;
	}

	struct hal_i2s_bus_host *host	   = pdev->ctlr;
	SPI_TypeDef		*spi	   = (SPI_TypeDef *)host->spi;
	bool			 use_tx	   = (pdev->async_tx != NULL);
	bool			 use_rx	   = (pdev->async_rx != NULL);
	DMA_TypeDef		*dma_tx	   = (DMA_TypeDef *)host->cfg.dma_tx.dma_handle;
	DMA_TypeDef		*dma_rx	   = (DMA_TypeDef *)host->cfg.dma_rx.dma_handle;
	uint32_t		 tx_stream = host->cfg.dma_tx.dma_stream;
	uint32_t		 rx_stream = host->cfg.dma_rx.dma_stream;

	uint32_t start = f407_time_ms();
	mt_err_t ret   = MINI_OK;

	while ((use_tx && !f407_dma_is_active_tc(dma_tx, tx_stream)) ||
	       (use_rx && !f407_dma_is_active_tc(dma_rx, rx_stream)))
	{
		if ((use_tx && f407_dma_is_active_te(dma_tx, tx_stream)) ||
		    (use_rx && f407_dma_is_active_te(dma_rx, rx_stream)))
		{
			ret = MINI_ERR_IO;
			goto done;
		}
		if (timeout_ms == 0U)
		{
			return MINI_ERR_AGAIN;
		}
		if (f407_timeout_expired(start, timeout_ms))
		{
			ret = MINI_ERR_TIMEOUT;
			goto done;
		}
	}

	ret = i2s_wait_bsy(spi, start, timeout_ms ? timeout_ms : 100U);

done:
	if (use_tx)
	{
		LL_SPI_DisableDMAReq_TX(spi);
		f407_dma_disable_wait(dma_tx, tx_stream);
		f407_dma_clear_all_flags(dma_tx, tx_stream);
	}
	if (use_rx)
	{
		LL_SPI_DisableDMAReq_RX(spi);
		f407_dma_disable_wait(dma_rx, rx_stream);
		f407_dma_clear_all_flags(dma_rx, rx_stream);
	}

	hal_i2s_callback_t cb	= pdev->async_cb;
	void		  *user = pdev->async_user;
	pdev->async_pending	= 0;
	pdev->async_tx		= NULL;
	pdev->async_rx		= NULL;
	pdev->async_samples	= 0U;
	pdev->async_cb		= NULL;
	pdev->async_user	= NULL;

	if (ret == MINI_OK && cb != NULL)
	{
		cb(pdev, NULL, user);
	}
	return ret;
}
