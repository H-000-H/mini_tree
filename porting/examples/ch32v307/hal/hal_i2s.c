/**
 * @file hal_i2s.c
 * @brief CH32V307 I2S HAL (基于 WCH SPL ch32v30x_spi I2S 模式 / ch32v30x_dma / ch32v30x_gpio)
 * @note  CH32V307 移植要点:
 *        - 仅 SPI2 / SPI3 支持 I2S (均挂载 APB1), 时钟/引脚/I2S 参数均由 DTS 直投
 *        - DMA 通道与 AHB 时钟映射统一走 ch32_hal_dma.h; async 基于 DMA Normal 非阻塞启动 + poll 收尾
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
#include "ch32_hal_dma.h"
#include "ch32v30x_gpio.h"
#include "ch32v30x_rcc.h"
#include "ch32v30x_spi.h"
#include "core_riscv.h"
#include "mini_time.h"
#include "status.h"
#include <string.h>

/* 使能引脚时钟并配置 I2S 引脚复用与重映射 */
static void i2s_pin_apply(const struct hal_i2s_pin_cfg *pin)
{
	GPIO_InitTypeDef init;

	if ((pin->port == 0U) || (pin->pin == 0U))
		return;

	if (pin->clk_bus != 0U)
		RCC_APB2PeriphClockCmd(pin->clk_bus, ENABLE);

	GPIO_StructInit(&init);
	init.GPIO_Pin	= pin->pin;
	init.GPIO_Mode	= (pin->mode != 0U) ? (GPIOMode_TypeDef)pin->mode : GPIO_Mode_AF_PP;
	init.GPIO_Speed = (pin->speed != 0U) ? (GPIOSpeed_TypeDef)pin->speed : GPIO_Speed_50MHz;
	GPIO_Init((GPIO_TypeDef *)pin->port, &init);

	if (pin->af != 0U)
	{
		RCC_APB2PeriphClockCmd(RCC_APB2Periph_AFIO, ENABLE);
		GPIO_PinRemapConfig(pin->af, ENABLE);
	}
}

/* 判定音频传输等待是否超时 (timeout_ms==0 表示不等待) */
static bool i2s_timeout(uint32_t start_ms, uint32_t timeout_ms)
{
	if (timeout_ms == 0U)
		return true;
	return (uint32_t)(mini_time_ms() - start_ms) >= timeout_ms;
}

/* 按需切换 I2S 标准/位宽/采样率配置 (一致时跳过) */
static void i2s_apply_device_cfg(struct hal_i2s_bus_host *host,
				 const struct hal_i2s_device_config *cfg)
{
	SPI_TypeDef    *spi = (SPI_TypeDef *)host->spi;
	I2S_InitTypeDef init;

	if (host->hw_inited && (memcmp(&host->active_cfg, cfg, sizeof(*cfg)) == 0))
		return;

	I2S_Cmd(spi, DISABLE);
	I2S_StructInit(&init);
	init.I2S_Mode	    = (uint16_t)cfg->mode;
	init.I2S_Standard   = (uint16_t)cfg->standard;
	init.I2S_DataFormat = (uint16_t)cfg->data_format;
	init.I2S_MCLKOutput = (uint16_t)cfg->mclk_output;
	init.I2S_AudioFreq  = (cfg->audio_freq != 0U) ? cfg->audio_freq : I2S_AudioFreq_44k;
	init.I2S_CPOL	    = (uint16_t)cfg->cpollarity;
	I2S_Init(spi, &init);

	I2S_Cmd(spi, ENABLE);
	host->active_cfg = *cfg;
	host->hw_inited	 = true;
}

/* I2S 16-bit 采样轮询收发 */
static mt_err_t i2s_xfer_poll(SPI_TypeDef *spi, const uint16_t *tx, uint16_t *rx, size_t samples,
			      uint32_t timeout_ms)
{
	uint32_t start = mini_time_ms();

	if (tx != NULL)
	{
		for (size_t i = 0U; i < samples; i++)
		{
			while (SPI_I2S_GetFlagStatus(spi, SPI_I2S_FLAG_TXE) == RESET)
			{
				if (i2s_timeout(start, timeout_ms))
					return MINI_ERR_TIMEOUT;
			}
			SPI_I2S_SendData(spi, tx[i]);
		}
		while (SPI_I2S_GetFlagStatus(spi, SPI_I2S_FLAG_BSY) != RESET)
		{
			if (i2s_timeout(start, timeout_ms))
				return MINI_ERR_TIMEOUT;
		}
		return MINI_OK;
	}

	if (rx != NULL)
	{
		for (size_t i = 0U; i < samples; i++)
		{
			while (SPI_I2S_GetFlagStatus(spi, SPI_I2S_FLAG_RXNE) == RESET)
			{
				if (i2s_timeout(start, timeout_ms))
					return MINI_ERR_TIMEOUT;
			}
			rx[i] = SPI_I2S_ReceiveData(spi);
		}
		return MINI_OK;
	}

	return MINI_ERR_INVAL;
}

/* I2S 单次 Normal DMA 收发并有界等待完成 */
static mt_err_t i2s_xfer_dma(struct hal_i2s_bus_host *host, const uint16_t *tx, uint16_t *rx,
			     size_t samples, uint32_t timeout_ms)
{
	const struct hal_i2s_dma_config *dma_cfg = (tx != NULL) ? &host->cfg.dma_tx
								: &host->cfg.dma_rx;
	SPI_TypeDef			*spi	 = (SPI_TypeDef *)host->spi;
	DMA_Channel_TypeDef		*chan;
	DMA_InitTypeDef			 dma_init;
	uint16_t			 dma_req;
	uint32_t			 start;

	if ((dma_cfg->dma_enable == 0U) || (dma_cfg->dma_handle == 0U))
		return MINI_ERR_NOTSUPP;
	if (samples > 0xFFFFU)
		return MINI_ERR_INVAL;

	chan = ch32_dma_channel(dma_cfg->dma_handle, dma_cfg->dma_stream);
	if (chan == NULL)
		return MINI_ERR_INVAL;

	ch32_dma_clk_enable(dma_cfg->dma_handle);

	DMA_DeInit(chan);
	DMA_StructInit(&dma_init);
	dma_init.DMA_PeripheralBaseAddr = (uint32_t)(uintptr_t)&spi->DATAR;
	dma_init.DMA_MemoryBaseAddr	= (uint32_t)(uintptr_t)((tx != NULL) ? (const void *)tx
									     : (const void *)rx);
	dma_init.DMA_DIR		= (tx != NULL) ? DMA_DIR_PeripheralDST
						       : DMA_DIR_PeripheralSRC;
	dma_init.DMA_BufferSize		= (uint32_t)samples;
	dma_init.DMA_PeripheralInc	= DMA_PeripheralInc_Disable;
	dma_init.DMA_MemoryInc		= DMA_MemoryInc_Enable;
	dma_init.DMA_PeripheralDataSize = DMA_PeripheralDataSize_HalfWord;
	dma_init.DMA_MemoryDataSize	= DMA_MemoryDataSize_HalfWord;
	dma_init.DMA_Mode		= DMA_Mode_Normal;
	dma_init.DMA_Priority		= dma_cfg->dma_priority;
	dma_init.DMA_M2M		= DMA_M2M_Disable;
	DMA_Init(chan, &dma_init);

	dma_req = (tx != NULL) ? SPI_I2S_DMAReq_Tx : SPI_I2S_DMAReq_Rx;
	SPI_I2S_DMACmd(spi, dma_req, ENABLE);
	DMA_Cmd(chan, ENABLE);

	start = mini_time_ms();
	while (DMA_GetCurrDataCounter(chan) != 0U)
	{
		if (i2s_timeout(start, timeout_ms))
		{
			DMA_Cmd(chan, DISABLE);
			SPI_I2S_DMACmd(spi, dma_req, DISABLE);
			return MINI_ERR_TIMEOUT;
		}
	}

	if (tx != NULL)
	{
		while (SPI_I2S_GetFlagStatus(spi, SPI_I2S_FLAG_BSY) != RESET)
		{
			if (i2s_timeout(start, timeout_ms))
				break;
		}
	}

	DMA_Cmd(chan, DISABLE);
	SPI_I2S_DMACmd(spi, dma_req, DISABLE);
	return MINI_OK;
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
	if ((host == NULL) || (cfg == NULL) || (cfg->spi == 0U))
		return MINI_ERR_INVAL;

	if (host->hw_inited || (host->ref_count > 0))
		(void)hal_i2s_bus_host_deinit(host);

	host->cfg	   = *cfg;
	host->spi	   = cfg->spi;
	host->hw_idx	   = hw_idx;
	host->bus_ready	   = false;
	host->hw_inited	   = false;
	host->ref_count	   = 0;
	host->circ_running = 0;
	host->irq_mode	   = HAL_I2S_IRQ_NONE;
	(void)memset(&host->active_cfg, 0, sizeof(host->active_cfg));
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
	if (host == NULL)
		return MINI_ERR_INVAL;

	if (host->hw_inited)
	{
		if (host->cfg.irqn >= 0)
			NVIC_DisableIRQ((IRQn_Type)host->cfg.irqn);
		if (host->cfg.irqn_rx >= 0)
			NVIC_DisableIRQ((IRQn_Type)host->cfg.irqn_rx);
		if ((host->cfg.dma_tx.dma_enable != 0U) && (host->cfg.dma_tx.dma_handle != 0U))
		{
			DMA_Channel_TypeDef *tch = ch32_dma_channel(host->cfg.dma_tx.dma_handle,
								    host->cfg.dma_tx.dma_stream);
			if (tch != NULL)
			{
				DMA_ITConfig(tch, DMA_IT_TC | DMA_IT_HT, DISABLE);
				DMA_Cmd(tch, DISABLE);
			}
		}
		if ((host->cfg.dma_rx.dma_enable != 0U) && (host->cfg.dma_rx.dma_handle != 0U))
		{
			DMA_Channel_TypeDef *rch = ch32_dma_channel(host->cfg.dma_rx.dma_handle,
								    host->cfg.dma_rx.dma_stream);
			if (rch != NULL)
			{
				DMA_ITConfig(rch, DMA_IT_TC | DMA_IT_HT, DISABLE);
				DMA_Cmd(rch, DISABLE);
			}
		}
		if (host->spi != 0U)
		{
			SPI_I2S_DMACmd((SPI_TypeDef *)host->spi, SPI_I2S_DMAReq_Tx | SPI_I2S_DMAReq_Rx, DISABLE);
			I2S_Cmd((SPI_TypeDef *)host->spi, DISABLE);
			SPI_I2S_DeInit((SPI_TypeDef *)host->spi);
		}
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
	if ((pdev == NULL) || (host == NULL) || (cfg == NULL))
		return MINI_ERR_INVAL;

	while ((pdev->hw_open > 0) && (pdev->ctlr != NULL))
		(void)hal_i2s_dev_hw_close(pdev);

	pdev->ctlr	    = host;
	pdev->cfg	    = *cfg;
	pdev->hw_open	    = 0;
	pdev->async_pending = 0;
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
	if (pdev == NULL)
		return MINI_ERR_INVAL;

	while ((pdev->hw_open > 0) && (pdev->ctlr != NULL))
		(void)hal_i2s_dev_hw_close(pdev);

	pdev->ctlr	    = NULL;
	pdev->hw_open	    = 0;
	pdev->async_pending = 0;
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
	struct hal_i2s_bus_host *host;

	if ((pdev == NULL) || (pdev->ctlr == NULL))
		return MINI_ERR_INVAL;

	host = pdev->ctlr;
	if (host->ref_count == 0)
	{
		if (host->cfg.spi_clk_periph != 0U)
			RCC_APB1PeriphClockCmd(host->cfg.spi_clk_periph, ENABLE);

		i2s_pin_apply(&host->cfg.ws);
		i2s_pin_apply(&host->cfg.ck);
		i2s_pin_apply(&host->cfg.sd);
		i2s_pin_apply(&host->cfg.mck);

		if (host->cfg.it_enable != 0U)
		{
			if (host->cfg.irqn >= 0)
			{
				NVIC_SetPriority((IRQn_Type)host->cfg.irqn,
						 (uint8_t)host->cfg.irq_priority);
				NVIC_EnableIRQ((IRQn_Type)host->cfg.irqn);
			}
			if (host->cfg.irqn_rx >= 0)
			{
				NVIC_SetPriority((IRQn_Type)host->cfg.irqn_rx,
						 (uint8_t)host->cfg.irq_priority);
				NVIC_EnableIRQ((IRQn_Type)host->cfg.irqn_rx);
			}
		}
		host->bus_ready = true;
	}

	host->ref_count++;
	pdev->hw_open++;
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
	struct hal_i2s_bus_host *host;

	if ((pdev == NULL) || (pdev->ctlr == NULL))
		return MINI_ERR_INVAL;

	host = pdev->ctlr;
	if (pdev->hw_open <= 0)
		return MINI_OK;

	pdev->hw_open--;
	if (host->ref_count > 0)
		host->ref_count--;

	if ((host->ref_count == 0) && host->hw_inited)
	{
		if (host->circ_running || pdev->async_pending)
		{
			MINI_IGNORE_RESULT(hal_i2s_dma_circ_stop(pdev));
			pdev->async_pending = 0;
		}
		if (host->cfg.irqn >= 0)
			NVIC_DisableIRQ((IRQn_Type)host->cfg.irqn);
		if (host->cfg.irqn_rx >= 0)
			NVIC_DisableIRQ((IRQn_Type)host->cfg.irqn_rx);
		I2S_Cmd((SPI_TypeDef *)host->spi, DISABLE);
		host->hw_inited = false;
		host->bus_ready = false;
	}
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
	struct hal_i2s_bus_host		*host;
	const struct hal_i2s_dma_config *dma_cfg;
	bool				 dma_ready;

	if ((pdev == NULL) || (pdev->ctlr == NULL))
		return MINI_ERR_INVAL;
	if (samples == 0U)
		return MINI_OK;
	if ((tx == NULL) && (rx == NULL))
		return MINI_ERR_INVAL;

	host = pdev->ctlr;
	i2s_apply_device_cfg(host, &pdev->cfg);

	dma_cfg	  = (tx != NULL) ? &host->cfg.dma_tx : &host->cfg.dma_rx;
	dma_ready = (dma_cfg->dma_enable != 0U) && (dma_cfg->dma_handle != 0U);

	if ((xfer_mode == HAL_I2S_XFER_DMA) && !dma_ready)
		return MINI_ERR_NOTSUPP;

	if ((xfer_mode == HAL_I2S_XFER_DMA) || ((xfer_mode == HAL_I2S_XFER_AUTO) && dma_ready))
		return i2s_xfer_dma(host, tx, rx, samples, timeout_ms);

	return i2s_xfer_poll((SPI_TypeDef *)host->spi, tx, rx, samples, timeout_ms);
}

/**
 * @brief 设置 I2S DMA 中断模式
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 配置半传输/全传输中断开关。
 *        - 不应做: 不得在未使能对应流时直接触发虚假完成回调。
 */
mt_err_t hal_i2s_set_dma_irq_mode(struct hal_i2s_dev *pdev, uint32_t irq_mode)
{
	if ((pdev == NULL) || (pdev->ctlr == NULL) || (irq_mode > HAL_I2S_IRQ_HT_TC))
		return MINI_ERR_INVAL;
	if (pdev->ctlr->circ_running)
		return MINI_ERR_BUSY;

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
	if ((pdev == NULL) || (pdev->ctlr == NULL) || (irq_mode == NULL))
		return MINI_ERR_INVAL;

	*irq_mode = pdev->ctlr->irq_mode;
	return MINI_OK;
}

/**
 * @brief 启动 I2S DMA 循环模式 (ping-pong / 环形音频流)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 按 tx_enable/rx_enable 启动对应方向的循环 DMA。
 *        - 不应做: 不得在内部阻塞等待缓冲区填满。
 */
mt_err_t hal_i2s_dma_circ_start(struct hal_i2s_dev *pdev, int tx_enable, int rx_enable)
{
	struct hal_i2s_bus_host		*host;
	const struct hal_i2s_dma_config *dma_cfg;
	DMA_Channel_TypeDef		*chan;
	DMA_InitTypeDef			 dma_init;
	SPI_TypeDef			*spi;
	uint32_t			 it_bits = 0U;

	if ((pdev == NULL) || (pdev->ctlr == NULL) || (!tx_enable && !rx_enable))
		return MINI_ERR_INVAL;

	host = pdev->ctlr;
	if (host->cfg.circ_fifo == NULL)
		return MINI_ERR_NOTSUPP;

	dma_cfg = tx_enable ? &host->cfg.dma_tx : &host->cfg.dma_rx;
	if ((dma_cfg->dma_enable == 0U) || (dma_cfg->dma_handle == 0U))
		return MINI_ERR_NOTSUPP;

	chan = ch32_dma_channel(dma_cfg->dma_handle, dma_cfg->dma_stream);
	if (chan == NULL)
		return MINI_ERR_INVAL;

	i2s_apply_device_cfg(host, &pdev->cfg);
	spi = (SPI_TypeDef *)host->spi;

	ch32_dma_clk_enable(dma_cfg->dma_handle);

	DMA_DeInit(chan);
	DMA_StructInit(&dma_init);
	dma_init.DMA_PeripheralBaseAddr = (uint32_t)(uintptr_t)&spi->DATAR;
	dma_init.DMA_MemoryBaseAddr	= (uint32_t)(uintptr_t)host->cfg.circ_fifo->buf;
	dma_init.DMA_DIR		= tx_enable ? DMA_DIR_PeripheralDST : DMA_DIR_PeripheralSRC;
	dma_init.DMA_BufferSize		= (uint32_t)host->cfg.circ_fifo->size;
	dma_init.DMA_PeripheralInc	= DMA_PeripheralInc_Disable;
	dma_init.DMA_MemoryInc		= DMA_MemoryInc_Enable;
	dma_init.DMA_PeripheralDataSize = DMA_PeripheralDataSize_HalfWord;
	dma_init.DMA_MemoryDataSize	= DMA_MemoryDataSize_HalfWord;
	dma_init.DMA_Mode		= DMA_Mode_Circular;
	dma_init.DMA_Priority		= dma_cfg->dma_priority;
	dma_init.DMA_M2M		= DMA_M2M_Disable;
	DMA_Init(chan, &dma_init);

	if ((host->irq_mode & HAL_I2S_IRQ_TC) != 0U)
		it_bits |= DMA_IT_TC;
	if ((host->irq_mode & HAL_I2S_IRQ_HT) != 0U)
		it_bits |= DMA_IT_HT;
	if (it_bits != 0U)
		DMA_ITConfig(chan, it_bits, ENABLE);

	SPI_I2S_DMACmd(spi, tx_enable ? SPI_I2S_DMAReq_Tx : SPI_I2S_DMAReq_Rx, ENABLE);
	DMA_Cmd(chan, ENABLE);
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
	struct hal_i2s_bus_host *host;
	DMA_Channel_TypeDef	*chan;
	SPI_TypeDef		*spi;

	if ((pdev == NULL) || (pdev->ctlr == NULL))
		return MINI_ERR_INVAL;

	host = pdev->ctlr;
	spi  = (SPI_TypeDef *)host->spi;

	SPI_I2S_DMACmd(spi, SPI_I2S_DMAReq_Tx | SPI_I2S_DMAReq_Rx, DISABLE);

	if (host->cfg.dma_tx.dma_handle != 0U)
	{
		chan = ch32_dma_channel(host->cfg.dma_tx.dma_handle, host->cfg.dma_tx.dma_stream);
		if (chan != NULL)
		{
			DMA_ITConfig(chan, DMA_IT_TC | DMA_IT_HT, DISABLE);
			DMA_Cmd(chan, DISABLE);
		}
	}
	if (host->cfg.dma_rx.dma_handle != 0U)
	{
		chan = ch32_dma_channel(host->cfg.dma_rx.dma_handle, host->cfg.dma_rx.dma_stream);
		if (chan != NULL)
		{
			DMA_ITConfig(chan, DMA_IT_TC | DMA_IT_HT, DISABLE);
			DMA_Cmd(chan, DISABLE);
		}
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
	if ((pdev == NULL) || (pdev->ctlr == NULL) || (data == NULL) || (samples == 0U))
		return MINI_ERR_INVAL;
	if (pdev->ctlr->cfg.circ_fifo == NULL)
		return MINI_ERR_NOTSUPP;

	for (uint32_t i = 0U; i < samples; i++)
	{
		if (fifo_write_data(pdev->ctlr->cfg.circ_fifo, (fifo_data_type)data[i]) != BUFF_OK)
			return MINI_ERR_NOMEM;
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
	if ((pdev == NULL) || (pdev->ctlr == NULL) || (data == NULL) || (samples == 0U))
		return MINI_ERR_INVAL;
	if (pdev->ctlr->cfg.circ_fifo == NULL)
		return MINI_ERR_NOTSUPP;

	for (uint32_t i = 0U; i < samples; i++)
	{
		fifo_data_type val = 0;
		if (fifo_read_data(pdev->ctlr->cfg.circ_fifo, &val) != BUFF_OK)
			return MINI_ERR_AGAIN;
		data[i] = (uint16_t)val;
	}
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
	struct hal_i2s_bus_host		*host;
	const struct hal_i2s_dma_config *dma_cfg;
	DMA_Channel_TypeDef		*chan;
	DMA_InitTypeDef			 dma_init;
	SPI_TypeDef			*spi;
	uint16_t			 dma_req;

	if ((pdev == NULL) || (pdev->ctlr == NULL) || (samples == 0U) || (samples > 0xFFFFU) ||
	    ((tx == NULL) && (rx == NULL)))
		return MINI_ERR_INVAL;

	host = pdev->ctlr;
	if (pdev->async_pending || host->circ_running)
		return MINI_ERR_BUSY;

	dma_cfg = (tx != NULL) ? &host->cfg.dma_tx : &host->cfg.dma_rx;
	if ((dma_cfg->dma_enable == 0U) || (dma_cfg->dma_handle == 0U))
		return MINI_ERR_NOTSUPP;

	chan = ch32_dma_channel(dma_cfg->dma_handle, dma_cfg->dma_stream);
	if (chan == NULL)
		return MINI_ERR_INVAL;

	i2s_apply_device_cfg(host, &pdev->cfg);
	spi = (SPI_TypeDef *)host->spi;
	ch32_dma_clk_enable(dma_cfg->dma_handle);

	DMA_DeInit(chan);
	DMA_StructInit(&dma_init);
	dma_init.DMA_PeripheralBaseAddr = (uint32_t)(uintptr_t)&spi->DATAR;
	dma_init.DMA_MemoryBaseAddr	= (uint32_t)(uintptr_t)((tx != NULL) ? (const void *)tx
									     : (const void *)rx);
	dma_init.DMA_DIR		= (tx != NULL) ? DMA_DIR_PeripheralDST
						       : DMA_DIR_PeripheralSRC;
	dma_init.DMA_BufferSize		= (uint32_t)samples;
	dma_init.DMA_PeripheralInc	= DMA_PeripheralInc_Disable;
	dma_init.DMA_MemoryInc		= DMA_MemoryInc_Enable;
	dma_init.DMA_PeripheralDataSize = DMA_PeripheralDataSize_HalfWord;
	dma_init.DMA_MemoryDataSize	= DMA_MemoryDataSize_HalfWord;
	dma_init.DMA_Mode		= DMA_Mode_Normal;
	dma_init.DMA_Priority		= dma_cfg->dma_priority;
	dma_init.DMA_M2M		= DMA_M2M_Disable;
	DMA_Init(chan, &dma_init);

	if (host->cfg.it_enable != 0U)
		DMA_ITConfig(chan, DMA_IT_TC, ENABLE);

	pdev->async_tx	    = tx;
	pdev->async_rx	    = rx;
	pdev->async_samples = samples;
	pdev->async_cb	    = cb;
	pdev->async_user    = userdata;
	pdev->async_pending = 1;

	dma_req = (tx != NULL) ? SPI_I2S_DMAReq_Tx : SPI_I2S_DMAReq_Rx;
	SPI_I2S_DMACmd(spi, dma_req, ENABLE);
	DMA_Cmd(chan, ENABLE);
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
	struct hal_i2s_bus_host		*host;
	const struct hal_i2s_dma_config *dma_cfg;
	DMA_Channel_TypeDef		*chan;
	SPI_TypeDef			*spi;
	uint16_t			 dma_req;
	uint32_t			 start;
	bool				 is_tx;

	if ((pdev == NULL) || (pdev->ctlr == NULL))
		return MINI_ERR_INVAL;
	if (!pdev->async_pending)
		return MINI_OK;

	host	= pdev->ctlr;
	spi	= (SPI_TypeDef *)host->spi;
	is_tx	= (pdev->async_tx != NULL);
	dma_cfg = is_tx ? &host->cfg.dma_tx : &host->cfg.dma_rx;
	dma_req = is_tx ? SPI_I2S_DMAReq_Tx : SPI_I2S_DMAReq_Rx;
	chan	= ch32_dma_channel(dma_cfg->dma_handle, dma_cfg->dma_stream);
	if (chan == NULL)
		return MINI_ERR_INVAL;

	/* 发送方向须额外等 BSY 清零, 防止移位寄存器末采样尚未发完就被关流截断 */
	start = mini_time_ms();
	while ((DMA_GetCurrDataCounter(chan) != 0U) ||
	       (is_tx && (SPI_I2S_GetFlagStatus(spi, SPI_I2S_FLAG_BSY) != RESET)))
	{
		if (timeout_ms == 0U)
			return MINI_ERR_AGAIN;
		if (i2s_timeout(start, timeout_ms))
		{
			DMA_Cmd(chan, DISABLE);
			DMA_ITConfig(chan, DMA_IT_TC | DMA_IT_HT, DISABLE);
			SPI_I2S_DMACmd(spi, dma_req, DISABLE);
			pdev->async_pending = 0;
			return MINI_ERR_TIMEOUT;
		}
	}

	DMA_Cmd(chan, DISABLE);
	DMA_ITConfig(chan, DMA_IT_TC | DMA_IT_HT, DISABLE);
	SPI_I2S_DMACmd(spi, dma_req, DISABLE);
	pdev->async_pending = 0;

	if (pdev->async_cb != NULL)
		pdev->async_cb(pdev, NULL, pdev->async_user);

	return MINI_OK;
}
