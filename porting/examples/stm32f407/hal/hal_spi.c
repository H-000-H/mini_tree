/**
 * @file hal_spi.c
 * @brief STM32F407ZGT6 SPI HAL 强实现 (100% LL_SPI / LL_DMA / LL_GPIO / LL_RCC)
 *
 * 修复旧版 F407 移植中的关键 Bug:
 *   1. 波特率预分频不再硬编码 APB=42MHz，改由 LL_RCC_GetSystemClocksFreq() 动态按 SPI1(APB2)
 *      / SPI2,3(APB1) 实际总线频率选档。
 *   2. DMA Stream 关闭后等待 EN 清零，启动前清除全部 5 个标志 (TC/HT/TE/DME/FE)，并检测 TE 错误。
 *   3. 仅在 DMA 传输期间开启 DMAReq，避免污染轮询传输；切换全双工/半双工方向前先关闭 SPI。
 *   4. 用逐字段比较替代 memcmp 避免结构体填充字节导致误重配；补齐 Slave 同步/队列发送接口。
 *
 * +-------------------------------------------------------------------------------------------------------------------------+
 * | VFS (vfs-spi.c) DTS -> HAL 字段映射                                                                                     |
 * +-------------+---------------------------------------------------+-------------------------------------------------------+
 * | 级别        | DTS 属性                                          | HAL 配置字段                                          |
 * +-------------+---------------------------------------------------+-------------------------------------------------------+
 * | Host 必选   | spi-base / spi-clk                                | cfg.spi / cfg.spi_clk_periph                          |
 * | Host 必选   | mosi/miso/sclk-{port,pin,clk,af}                  | cfg.{mosi,miso,sclk}.*                                |
 * | Host 可选   | mosi/miso/sclk-{output-type,speed,mode,pull}      | cfg.{mosi,miso,sclk}.*                                |
 * | Host 可选   | irqn / irq-priority / it-enable                   | cfg.{irqn,irq_priority,it_enable}                     |
 * | Host 可选   | max-trans(fer)-buffer / dma-{tx,rx}-cfg[14]       | cfg.{max_transfer_sz,dma_tx,dma_rx}                   |
 * | Client 必选 | cs-{port,pin,clk} / spi-mode / spi-max-frequency  | dev_cfg.{cs_*,mode,clock_speed_hz}                    |
 * | Client 可选 | transfer-direction / data-width / nss / bit-order | dev_cfg.{transfer_direction,data_width,nss,bit_order} |
 * | Client 可选 | crc-calculation / crc-poly / standard             | dev_cfg.{crc_calculation,crc_poly,standard}           |
 * +-------------+---------------------------------------------------+-------------------------------------------------------+
 */
#include "hal_spi.h"

#include "dt_config_gen.h"
#include "f407_hal_common.h"
#include "stm32f4xx_ll_bus.h"
#include "stm32f4xx_ll_dma.h"
#include "stm32f4xx_ll_gpio.h"
#include "stm32f4xx_ll_rcc.h"
#include "stm32f4xx_ll_spi.h"

#if defined(DTC_GEN_SPI_HOST_MAX) && !defined(DTC_GEN_STM32_SPI_HOST_MAX)
#define DTC_GEN_STM32_SPI_HOST_MAX DTC_GEN_SPI_HOST_MAX
#endif
#if defined(DTC_GEN_SPI_MAX_XFER) && !defined(DTC_GEN_STM32_SPI_MAX_XFER)
#define DTC_GEN_STM32_SPI_MAX_XFER DTC_GEN_SPI_MAX_XFER
#endif
#ifndef DTC_GEN_STM32_SPI_HOST_MAX
#define DTC_GEN_STM32_SPI_HOST_MAX 3
#endif
#ifndef DTC_GEN_STM32_SPI_MAX_XFER
#define DTC_GEN_STM32_SPI_MAX_XFER 512U
#endif

#undef HAL_SPI_HOST_MAX
#define HAL_SPI_HOST_MAX DTC_GEN_STM32_SPI_HOST_MAX
#undef HAL_SPI_MAX_XFER
#define HAL_SPI_MAX_XFER DTC_GEN_STM32_SPI_MAX_XFER

#define SPI_OR_DEF(v, d) ((v) ? (v) : (d))

static uint8_t s_dummy_tx[HAL_SPI_HOST_MAX][HAL_SPI_MAX_XFER] MINI_ALIGNED(32);
static uint8_t s_dummy_rx[HAL_SPI_HOST_MAX][HAL_SPI_MAX_XFER] MINI_ALIGNED(32);

static bool spi_dev_cfg_equal(const struct hal_spi_device_config *a,
			      const struct hal_spi_device_config *b)
{
	return (a->mode == b->mode) && (a->clock_speed_hz == b->clock_speed_hz) &&
	       (a->cs_port == b->cs_port) && (a->cs_pin == b->cs_pin) &&
	       (a->cs_clk_periph == b->cs_clk_periph) &&
	       (a->transfer_direction == b->transfer_direction) &&
	       (a->data_width == b->data_width) && (a->nss == b->nss) &&
	       (a->bit_order == b->bit_order) && (a->crc_calculation == b->crc_calculation) &&
	       (a->crc_poly == b->crc_poly) && (a->standard == b->standard);
}

static void spi_config_af_pin(const struct hal_spi_pin_cfg *pin)
{
	if (!pin || !pin->port || !pin->pin)
	{
		return;
	}

	LL_GPIO_InitTypeDef init;
	LL_GPIO_StructInit(&init);
	init.Pin	= pin->pin;
	init.Mode	= pin->mode ? pin->mode : LL_GPIO_MODE_ALTERNATE;
	init.Pull	= pin->pull;
	init.Alternate	= pin->af;
	init.Speed	= pin->speed ? pin->speed : LL_GPIO_SPEED_FREQ_VERY_HIGH;
	init.OutputType = pin->output_type;

	f407_gpio_clk_enable(pin->port, pin->clk_bus);
	LL_GPIO_Init((GPIO_TypeDef *)pin->port, &init);
}

static void spi_reset_af_pin(const struct hal_spi_pin_cfg *pin)
{
	if (!pin || !pin->port || !pin->pin)
	{
		return;
	}
	GPIO_TypeDef *port = (GPIO_TypeDef *)pin->port;
	LL_GPIO_SetPinMode(port, pin->pin, LL_GPIO_MODE_ANALOG);
	LL_GPIO_SetPinPull(port, pin->pin, LL_GPIO_PULL_NO);
}

static void spi_enable_periph_clk(uintptr_t spi_base, uint32_t clk_periph)
{
	if (spi_base == SPI1_BASE)
	{
		LL_APB2_GRP1_EnableClock(clk_periph ? clk_periph : LL_APB2_GRP1_PERIPH_SPI1);
	}
	else
	{
		uint32_t bit = clk_periph;
		if (bit == 0U)
		{
			bit = (spi_base == SPI2_BASE) ? LL_APB1_GRP1_PERIPH_SPI2
						      : LL_APB1_GRP1_PERIPH_SPI3;
		}
		LL_APB1_GRP1_EnableClock(bit);
	}
}

static uint32_t spi_calc_prescaler(uintptr_t spi_base, uint32_t target_hz)
{
	static const uint32_t s_ll_div[8] = {
		LL_SPI_BAUDRATEPRESCALER_DIV2,	 LL_SPI_BAUDRATEPRESCALER_DIV4,
		LL_SPI_BAUDRATEPRESCALER_DIV8,	 LL_SPI_BAUDRATEPRESCALER_DIV16,
		LL_SPI_BAUDRATEPRESCALER_DIV32,	 LL_SPI_BAUDRATEPRESCALER_DIV64,
		LL_SPI_BAUDRATEPRESCALER_DIV128, LL_SPI_BAUDRATEPRESCALER_DIV256};

	if (target_hz == 0U)
	{
		return LL_SPI_BAUDRATEPRESCALER_DIV256;
	}

	LL_RCC_ClocksTypeDef clks;
	LL_RCC_GetSystemClocksFreq(&clks);
	uint32_t pclk = (spi_base == SPI1_BASE) ? clks.PCLK2_Frequency : clks.PCLK1_Frequency;
	if (pclk == 0U)
	{
		pclk = SystemCoreClock / 2U;
	}

	for (uint32_t i = 0U; i < 8U; i++)
	{
		uint32_t div = 2U << i;
		if ((pclk / div) <= target_hz)
		{
			return s_ll_div[i];
		}
	}
	return LL_SPI_BAUDRATEPRESCALER_DIV256;
}

static void spi_cs_gpio_init(const struct hal_spi_device_config *cfg)
{
	if (!cfg || !cfg->cs_port || cfg->cs_pin < 0)
	{
		return;
	}

	f407_gpio_clk_enable(cfg->cs_port, cfg->cs_clk_periph);

	LL_GPIO_InitTypeDef init;
	LL_GPIO_StructInit(&init);
	init.Pin	= (uint32_t)cfg->cs_pin;
	init.Mode	= LL_GPIO_MODE_OUTPUT;
	init.Speed	= LL_GPIO_SPEED_FREQ_HIGH;
	init.OutputType = LL_GPIO_OUTPUT_PUSHPULL;
	init.Pull	= LL_GPIO_PULL_NO;
	LL_GPIO_Init((GPIO_TypeDef *)cfg->cs_port, &init);
	LL_GPIO_SetOutputPin((GPIO_TypeDef *)cfg->cs_port, (uint32_t)cfg->cs_pin);
}

static void spi_cs_assert(const struct hal_spi_device_config *cfg)
{
	if (cfg && cfg->cs_port && cfg->cs_pin >= 0)
	{
		LL_GPIO_ResetOutputPin((GPIO_TypeDef *)cfg->cs_port, (uint32_t)cfg->cs_pin);
	}
}

static void spi_cs_deassert(const struct hal_spi_device_config *cfg)
{
	if (cfg && cfg->cs_port && cfg->cs_pin >= 0)
	{
		LL_GPIO_SetOutputPin((GPIO_TypeDef *)cfg->cs_port, (uint32_t)cfg->cs_pin);
	}
}

static void spi_dma_init_static(const struct hal_spi_dma_config *cfg, uint32_t direction)
{
	if (!cfg || !cfg->dma_handle)
	{
		return;
	}

	DMA_TypeDef *dma = (DMA_TypeDef *)cfg->dma_handle;
	f407_dma_clk_enable(cfg->dma_handle);
	f407_dma_disable_wait(dma, cfg->dma_stream);
	f407_dma_clear_all_flags(dma, cfg->dma_stream);

	LL_DMA_InitTypeDef init;
	LL_DMA_StructInit(&init);
	init.PeriphOrM2MSrcAddress  = 0U;
	init.MemoryOrM2MDstAddress  = 0U;
	init.Direction		    = direction;
	init.Mode		    = cfg->dma_mode;
	init.PeriphOrM2MSrcIncMode  = cfg->dma_periph_inc;
	init.MemoryOrM2MDstIncMode  = SPI_OR_DEF(cfg->dma_mem_inc, LL_DMA_MEMORY_INCREMENT);
	init.PeriphOrM2MSrcDataSize = SPI_OR_DEF(cfg->dma_periph_data_size, LL_DMA_PDATAALIGN_BYTE);
	init.MemoryOrM2MDstDataSize = SPI_OR_DEF(cfg->dma_memory_size, LL_DMA_MDATAALIGN_BYTE);
	init.NbData		    = 0U;
	init.Channel		    = cfg->dma_channel;
	init.Priority		    = cfg->dma_priority;
	init.FIFOMode		    = cfg->dma_fifo_mode;
	init.FIFOThreshold	    = cfg->dma_fifo_threshold;
	init.MemBurst		    = cfg->dma_mem_burst;
	init.PeriphBurst	    = cfg->dma_periph_burst;
	LL_DMA_Init(dma, cfg->dma_stream, &init);
}

static mt_err_t spi_wait_idle(SPI_TypeDef *spi, uint32_t start, uint32_t timeout_ms)
{
	while (LL_SPI_IsActiveFlag_BSY(spi) != 0U)
	{
		if (timeout_ms > 0U && f407_timeout_expired(start, timeout_ms))
		{
			return MINI_ERR_TIMEOUT;
		}
	}
	return MINI_OK;
}

static void spi_set_direction_safe(SPI_TypeDef *spi, uint32_t want_dir)
{
	if (LL_SPI_GetTransferDirection(spi) == want_dir)
	{
		return;
	}
	LL_SPI_Disable(spi);
	LL_SPI_SetTransferDirection(spi, want_dir);
	LL_SPI_Enable(spi);
}

static mt_err_t spi_apply_dev_cfg(struct hal_spi_bus_host	     *host,
				  const struct hal_spi_device_config *dev_cfg)
{
	if (!host || !host->spi || !dev_cfg)
	{
		return MINI_ERR_IO;
	}

	SPI_TypeDef *spi = (SPI_TypeDef *)host->spi;
	LL_SPI_Disable(spi);

	LL_SPI_InitTypeDef init;
	LL_SPI_StructInit(&init);
	init.TransferDirection = dev_cfg->transfer_direction;
	init.Mode	   = (host->cfg.bus_role == HAL_SPI_BUS_ROLE_SLAVE) ? LL_SPI_MODE_SLAVE
									    : LL_SPI_MODE_MASTER;
	init.DataWidth	   = dev_cfg->data_width;
	init.ClockPolarity = (dev_cfg->mode & 2) ? LL_SPI_POLARITY_HIGH : LL_SPI_POLARITY_LOW;
	init.ClockPhase	   = (dev_cfg->mode & 1) ? LL_SPI_PHASE_2EDGE : LL_SPI_PHASE_1EDGE;
	init.NSS      = (dev_cfg->cs_port && dev_cfg->nss == 0U) ? LL_SPI_NSS_SOFT : dev_cfg->nss;
	init.BaudRate = spi_calc_prescaler(host->spi, dev_cfg->clock_speed_hz);
	init.BitOrder = dev_cfg->bit_order;
	init.CRCCalculation = dev_cfg->crc_calculation;
	init.CRCPoly	    = dev_cfg->crc_poly ? dev_cfg->crc_poly : 7U;

	if (LL_SPI_Init(spi, &init) != SUCCESS)
	{
		return MINI_ERR_IO;
	}

	LL_SPI_SetStandard(spi, dev_cfg->standard);
	LL_SPI_DisableDMAReq_TX(spi);
	LL_SPI_DisableDMAReq_RX(spi);
	LL_SPI_Enable(spi);
	return MINI_OK;
}

static mt_err_t spi_transfer_poll(struct hal_spi_bus_host	     *host,
				  const struct hal_spi_device_config *dev_cfg, const uint8_t *tx,
				  uint8_t *rx, size_t len, uint32_t timeout_ms)
{
	if (!host || !dev_cfg || !host->spi || len == 0U || len > HAL_SPI_MAX_XFER)
	{
		return MINI_ERR_INVAL;
	}

	SPI_TypeDef *spi     = (SPI_TypeDef *)host->spi;
	uint32_t     dir     = dev_cfg->transfer_direction;
	bool	     half_tx = (dir == LL_SPI_HALF_DUPLEX_TX);
	bool	     half_rx = (dir == LL_SPI_HALF_DUPLEX_RX);
	if ((half_tx && !tx) || (half_rx && !rx))
	{
		return MINI_ERR_INVAL;
	}

	uint32_t want_dir = half_tx ? LL_SPI_HALF_DUPLEX_TX
				    : (half_rx ? LL_SPI_HALF_DUPLEX_RX : LL_SPI_FULL_DUPLEX);
	spi_set_direction_safe(spi, want_dir);

	/* 清残留 RXNE 防止读到旧字节 */
	if (!half_tx && LL_SPI_IsActiveFlag_RXNE(spi) != 0U)
	{
		(void)LL_SPI_ReceiveData8(spi);
	}

	uint32_t start = f407_time_ms();
	uint32_t to    = timeout_ms ? timeout_ms : 1000U;
	spi_cs_assert(dev_cfg);

	for (size_t i = 0U; i < len; i++)
	{
		if (!half_rx)
		{
			while (LL_SPI_IsActiveFlag_TXE(spi) == 0U)
			{
				if (f407_timeout_expired(start, to))
				{
					spi_cs_deassert(dev_cfg);
					return MINI_ERR_TIMEOUT;
				}
			}
			LL_SPI_TransmitData8(spi, tx ? tx[i] : 0xFFU);
		}
		if (!half_tx)
		{
			while (LL_SPI_IsActiveFlag_RXNE(spi) == 0U)
			{
				if (f407_timeout_expired(start, to))
				{
					spi_cs_deassert(dev_cfg);
					return MINI_ERR_TIMEOUT;
				}
			}
			uint8_t val = LL_SPI_ReceiveData8(spi);
			if (rx)
			{
				rx[i] = val;
			}
		}
	}

	mt_err_t ret = spi_wait_idle(spi, start, to);
	spi_cs_deassert(dev_cfg);
	return ret;
}

static mt_err_t spi_transfer_dma(struct hal_spi_bus_host *host, const uint8_t *tx, uint8_t *rx,
				 size_t len, uint32_t timeout_ms)
{
	if (!host || !host->spi || len == 0U || len > HAL_SPI_MAX_XFER)
	{
		return MINI_ERR_INVAL;
	}

	SPI_TypeDef *spi    = (SPI_TypeDef *)host->spi;
	uint32_t     dir    = host->active_cfg.transfer_direction;
	bool	     use_tx = (dir != LL_SPI_HALF_DUPLEX_RX);
	bool	     use_rx = (dir != LL_SPI_HALF_DUPLEX_TX);

	if ((use_tx && !host->cfg.dma_tx.dma_enable) || (use_rx && !host->cfg.dma_rx.dma_enable))
	{
		return MINI_ERR_NOTSUPP;
	}
	if ((dir == LL_SPI_HALF_DUPLEX_TX && !tx) || (dir == LL_SPI_HALF_DUPLEX_RX && !rx))
	{
		return MINI_ERR_INVAL;
	}

	DMA_TypeDef *dma_tx    = (DMA_TypeDef *)host->cfg.dma_tx.dma_handle;
	DMA_TypeDef *dma_rx    = (DMA_TypeDef *)host->cfg.dma_rx.dma_handle;
	uint32_t     tx_stream = host->cfg.dma_tx.dma_stream;
	uint32_t     rx_stream = host->cfg.dma_rx.dma_stream;
	if ((use_tx && !dma_tx) || (use_rx && !dma_rx))
	{
		return MINI_ERR_IO;
	}

	uint32_t want_dir = (use_tx && !use_rx)	  ? LL_SPI_HALF_DUPLEX_TX
			    : (use_rx && !use_tx) ? LL_SPI_HALF_DUPLEX_RX
						  : LL_SPI_FULL_DUPLEX;
	spi_set_direction_safe(spi, want_dir);

	const uint8_t *tx_buf = tx;
	uint8_t	      *rx_buf = rx;
	if (use_tx && !tx_buf)
	{
		MINI_IGNORE_RESULT(mini_mem_set(s_dummy_tx[host->hw_idx], 0xFF, len));
		tx_buf = s_dummy_tx[host->hw_idx];
	}
	if (use_rx && !rx_buf)
	{
		rx_buf = s_dummy_rx[host->hw_idx];
	}

	if (use_rx && LL_SPI_IsActiveFlag_RXNE(spi) != 0U)
	{
		(void)LL_SPI_ReceiveData8(spi);
	}

	uint32_t start = f407_time_ms();
	uint32_t to    = timeout_ms ? timeout_ms : 1000U;
	mt_err_t ret   = MINI_OK;

	spi_cs_assert(&host->active_cfg);

	if (use_rx)
	{
		f407_dma_disable_wait(dma_rx, rx_stream);
		f407_dma_clear_all_flags(dma_rx, rx_stream);
		LL_DMA_ConfigAddresses(dma_rx, rx_stream, (uint32_t)(uintptr_t)&spi->DR,
				       (uint32_t)(uintptr_t)rx_buf,
				       LL_DMA_DIRECTION_PERIPH_TO_MEMORY);
		LL_DMA_SetDataLength(dma_rx, rx_stream, (uint32_t)len);
		LL_SPI_EnableDMAReq_RX(spi);
		LL_DMA_EnableStream(dma_rx, rx_stream);
	}
	if (use_tx)
	{
		f407_dma_disable_wait(dma_tx, tx_stream);
		f407_dma_clear_all_flags(dma_tx, tx_stream);
		LL_DMA_ConfigAddresses(dma_tx, tx_stream, (uint32_t)(uintptr_t)tx_buf,
				       (uint32_t)(uintptr_t)&spi->DR,
				       LL_DMA_DIRECTION_MEMORY_TO_PERIPH);
		LL_DMA_SetDataLength(dma_tx, tx_stream, (uint32_t)len);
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

	ret = spi_wait_idle(spi, start, to);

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
	spi_cs_deassert(&host->active_cfg);
	return ret;
}

/**
 * @brief 初始化 SPI 总线主机对象 (spi_bus_host_init 调用, 仅绑定与缓存)
 * @note  平台内部约定:
 *        - 应做: host==NULL 或 cfg==NULL 返回 MINI_ERR_INVAL; 缓存 host->spi 与 cfg 并置 host->bus_ready=false; 支持重复调用恢复配置。
 *        - 不应做: 不得在此使能 SPI 外设或拉动 CS 引脚 (由 dev_hw_open 统一配置引脚与上电)。
 */
mt_err_t hal_spi_bus_host_init(struct hal_spi_bus_host *host, int hw_idx,
			       const struct hal_spi_bus_config *cfg)
{
	if (!host || !cfg || hw_idx < 0 || hw_idx >= HAL_SPI_HOST_MAX)
	{
		return MINI_ERR_INVAL;
	}
	if (host->bus_ready)
	{
		return MINI_OK;
	}
	if (!cfg->spi)
	{
		return MINI_ERR_NODEV;
	}

	MINI_IGNORE_RESULT(mini_mem_set(host, 0, sizeof(*host)));
	host->cfg = *cfg;
	if (host->cfg.bus_role != HAL_SPI_BUS_ROLE_MASTER &&
	    host->cfg.bus_role != HAL_SPI_BUS_ROLE_SLAVE)
	{
		host->cfg.bus_role = HAL_SPI_BUS_ROLE_MASTER;
	}
	if (host->cfg.max_transfer_sz == 0U || host->cfg.max_transfer_sz > (size_t)HAL_SPI_MAX_XFER)
	{
		host->cfg.max_transfer_sz = (size_t)HAL_SPI_MAX_XFER;
	}

	spi_enable_periph_clk(cfg->spi, cfg->spi_clk_periph);
	spi_config_af_pin(&cfg->mosi);
	spi_config_af_pin(&cfg->miso);
	spi_config_af_pin(&cfg->sclk);

	if (cfg->dma_tx.dma_enable != 0U)
	{
		spi_dma_init_static(&cfg->dma_tx, LL_DMA_DIRECTION_MEMORY_TO_PERIPH);
	}
	if (cfg->dma_rx.dma_enable != 0U)
	{
		spi_dma_init_static(&cfg->dma_rx, LL_DMA_DIRECTION_PERIPH_TO_MEMORY);
	}

	host->spi	= cfg->spi;
	host->hw_idx	= hw_idx;
	host->bus_ready = true;
	return MINI_OK;
}

/**
 * @brief 反初始化 SPI 总线主机对象
 * @note  平台内部约定:
 *        - 应做: host==NULL 返回 MINI_ERR_INVAL; 关闭 SPI 控制器并清 host->bus_ready=false。
 *        - 不应做: 不得在未检查引用时破坏其它未关闭外设的共享总线时钟。
 */
mt_err_t hal_spi_bus_host_deinit(struct hal_spi_bus_host *host)
{
	if (!host)
	{
		return MINI_ERR_INVAL;
	}
	if (!host->bus_ready)
	{
		return MINI_OK;
	}

	if (host->spi)
	{
		SPI_TypeDef *spi = (SPI_TypeDef *)host->spi;
		LL_SPI_DisableDMAReq_TX(spi);
		LL_SPI_DisableDMAReq_RX(spi);
		LL_SPI_Disable(spi);
		MINI_IGNORE_RESULT(LL_SPI_DeInit(spi));
	}
	if (host->cfg.irqn >= 0)
	{
		NVIC_DisableIRQ((IRQn_Type)host->cfg.irqn);
	}
	spi_reset_af_pin(&host->cfg.mosi);
	spi_reset_af_pin(&host->cfg.miso);
	spi_reset_af_pin(&host->cfg.sclk);

	host->bus_ready = false;
	host->hw_inited = false;
	host->ref_count = 0;
	return MINI_OK;
}

/**
 * @brief 初始化并绑定 SPI 从设备到总线主机
 * @note  平台内部约定:
 *        - 应做: pdev==NULL、host==NULL 或 dev_cfg==NULL 返回 MINI_ERR_INVAL; 绑定 pdev->ctlr=host 与设备配置。
 *        - 不应做: 不得在此直接操作 SPI 控制器寄存器或拉低片选。
 */
mt_err_t hal_spi_dev_init(struct hal_spi_dev *pdev, struct hal_spi_bus_host *host,
			  const struct hal_spi_device_config *dev_cfg)
{
	if (!pdev || !host || !dev_cfg)
	{
		return MINI_ERR_INVAL;
	}
	if ((pdev->hw_open != 0) && (pdev->ctlr != NULL))
	{
		MINI_IGNORE_RESULT(hal_spi_dev_hw_close(pdev));
	}

	MINI_IGNORE_RESULT(mini_mem_set(pdev, 0, sizeof(*pdev)));
	pdev->ctlr = host;
	pdev->cfg  = *dev_cfg;
	return MINI_OK;
}

/**
 * @brief 打开 SPI 设备并配置硬件参数 (支持运行期改 cfg 后再次调用重配)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 配好 MOSI/MISO/SCLK 复用、初始化 CS 为高电平空闲态、
 *          按 dev->cfg 应用位宽/位序/速率并使能 SPI, 置 host->bus_ready=true、host->hw_inited=true 并维护 ref_count。
 *        - 不应做: 运行期重配再次调用时不得丢失主机角色位 (Master) 或误将 CS 拉低。
 */
mt_err_t hal_spi_dev_hw_open(struct hal_spi_dev *pdev)
{
	if (!pdev || !pdev->ctlr)
	{
		return MINI_ERR_INVAL;
	}
	if (pdev->hw_open)
	{
		return MINI_OK;
	}

	struct hal_spi_bus_host *host = pdev->ctlr;
	if (!host->bus_ready)
	{
		return MINI_ERR_INVAL;
	}

	mt_err_t ret = spi_apply_dev_cfg(host, &pdev->cfg);
	if (ret != MINI_OK)
	{
		return ret;
	}

	spi_cs_gpio_init(&pdev->cfg);
	pdev->hw_open	= 1;
	host->hw_inited = true;
	host->ref_count++;
	host->active_cfg = pdev->cfg;
	return MINI_OK;
}

/**
 * @brief 关闭 SPI 设备硬件
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 关闭 SPI 使能位 (如 SPE=0) 并确保 CS 维持高电平空闲态。
 *        - 不应做: 不得在关闭时释放 CS 引脚为低电平或悬空输入导致从机误选中。
 */
mt_err_t hal_spi_dev_hw_close(struct hal_spi_dev *pdev)
{
	if (!pdev || !pdev->ctlr)
	{
		return MINI_ERR_INVAL;
	}
	if (!pdev->hw_open)
	{
		return MINI_OK;
	}

	spi_cs_deassert(&pdev->cfg);
	struct hal_spi_bus_host *host = pdev->ctlr;
	if (host->ref_count > 0)
	{
		host->ref_count--;
	}
	if (host->ref_count == 0 && host->spi)
	{
		LL_SPI_Disable((SPI_TypeDef *)host->spi);
		host->hw_inited = false;
	}
	pdev->hw_open = 0;
	return MINI_OK;
}

/**
 * @brief SPI 同步传输
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 或 len==0 返回 MINI_ERR_INVAL; 同时支持全双工、仅 TX (rx==NULL) 与仅 RX (tx==NULL),
 *          传输前拉低 CS、结束后释放 CS 高电平。
 *        - 不应做: 不得在 tx==NULL 或 rx==NULL 时解引用空指针 (仅 RX 时应发送 dummy 字节如 0xFF 驱动时钟)。
 */
mt_err_t hal_spi_sync(struct hal_spi_dev *pdev, const uint8_t *tx, uint8_t *rx, size_t len,
		      uint32_t timeout_ms, uint32_t xfer_mode)
{
	if (!pdev || !pdev->ctlr || !pdev->hw_open || len == 0U)
	{
		return MINI_ERR_INVAL;
	}
	if (pdev->ctlr->cfg.bus_role != HAL_SPI_BUS_ROLE_MASTER)
	{
		return MINI_ERR_INVAL;
	}
	if (len > pdev->ctlr->cfg.max_transfer_sz || xfer_mode > HAL_SPI_XFER_DMA)
	{
		return MINI_ERR_INVAL;
	}

	if (!spi_dev_cfg_equal(&pdev->ctlr->active_cfg, &pdev->cfg))
	{
		mt_err_t ret = spi_apply_dev_cfg(pdev->ctlr, &pdev->cfg);
		if (ret != MINI_OK)
		{
			return ret;
		}
		spi_cs_gpio_init(&pdev->cfg);
		pdev->ctlr->active_cfg = pdev->cfg;
	}

	if (xfer_mode == HAL_SPI_XFER_POLL)
	{
		return spi_transfer_poll(pdev->ctlr, &pdev->cfg, tx, rx, len, timeout_ms);
	}
	if (xfer_mode == HAL_SPI_XFER_DMA)
	{
		return spi_transfer_dma(pdev->ctlr, tx, rx, len, timeout_ms);
	}

	/* AUTO: DMA 通道齐全时优先 DMA，否则回退轮询 */
	uint32_t dir = pdev->cfg.transfer_direction;
	bool dma_ok  = (dir == LL_SPI_HALF_DUPLEX_RX || pdev->ctlr->cfg.dma_tx.dma_enable != 0U) &&
		       (dir == LL_SPI_HALF_DUPLEX_TX || pdev->ctlr->cfg.dma_rx.dma_enable != 0U);
	if (dma_ok)
	{
		mt_err_t ret = spi_transfer_dma(pdev->ctlr, tx, rx, len, timeout_ms);
		if (ret != MINI_ERR_NOTSUPP)
		{
			return ret;
		}
	}
	return spi_transfer_poll(pdev->ctlr, &pdev->cfg, tx, rx, len, timeout_ms);
}

/**
 * @brief SPI 异步传输
 * @note  平台内部约定:
 *        - 应做: 支持异步/DMA 时非阻塞启动; 未实现时必须返回 MINI_ERR_NOTSUPP (供上层自动回退到同步路径)。
 *        - 不应做: 不得在异步接口内阻塞等待传输完成。
 */
mt_err_t hal_spi_transfer_async(struct hal_spi_dev *pdev, const uint8_t *tx, uint8_t *rx,
				size_t len, hal_spi_callback_t cb, void *userdata)
{
	(void)pdev;
	(void)tx;
	(void)rx;
	(void)len;
	(void)cb;
	(void)userdata;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief SPI 轮询等待传输完成
 * @note  平台内部约定:
 *        - 应做: 支持异步/轮询机制时等待完成并释放 CS; 未实现时必须返回 MINI_ERR_NOTSUPP。
 *        - 不应做: 不得在未实现时返回 MINI_OK 假成功。
 */
mt_err_t hal_spi_transfer_poll(struct hal_spi_dev *pdev, uint32_t timeout_ms)
{
	(void)pdev;
	(void)timeout_ms;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 获取 SPI 异步传输结果
 * @note  平台内部约定:
 *        - 应做: 支持异步传输时回传实际接收长度; 未实现时必须返回 MINI_ERR_NOTSUPP。
 *        - 不应做: 不得越界写入 rx_data (需受 rx_cap 限制)。
 */
mt_err_t hal_spi_get_trans_result(struct hal_spi_dev *pdev, uint8_t *rx_data, size_t rx_cap,
				  size_t *trans_len, uint32_t timeout_ms)
{
	if (!pdev || !pdev->ctlr || !pdev->hw_open || !rx_data || rx_cap == 0U || !trans_len)
	{
		return MINI_ERR_INVAL;
	}
	if (pdev->ctlr->cfg.bus_role != HAL_SPI_BUS_ROLE_SLAVE)
	{
		return MINI_ERR_NOTSUPP;
	}

	mt_err_t ret = hal_spi_slave_sync(pdev, NULL, rx_data, rx_cap, timeout_ms);
	*trans_len   = (ret == MINI_OK) ? rx_cap : 0U;
	return ret;
}

/**
 * @brief SPI 从机同步传输
 * @note  平台内部约定:
 *        - 应做: 支持从机模式时在超时内完成主从交换; 未实现时必须返回 MINI_ERR_NOTSUPP。
 *        - 不应做: 不得在从机模式下主动拉低片选或输出 SCLK。
 */
mt_err_t hal_spi_slave_sync(struct hal_spi_dev *pdev, const uint8_t *tx, uint8_t *rx, size_t len,
			    uint32_t timeout_ms)
{
	if (!pdev || !pdev->ctlr || !pdev->hw_open || !pdev->ctlr->spi || len == 0U ||
	    len > pdev->ctlr->cfg.max_transfer_sz)
	{
		return MINI_ERR_INVAL;
	}
	if (pdev->ctlr->cfg.bus_role != HAL_SPI_BUS_ROLE_SLAVE)
	{
		return MINI_ERR_INVAL;
	}

	SPI_TypeDef *spi   = (SPI_TypeDef *)pdev->ctlr->spi;
	uint32_t     start = f407_time_ms();
	uint32_t     to	   = timeout_ms ? timeout_ms : 1000U;

	for (size_t i = 0U; i < len; i++)
	{
		while (LL_SPI_IsActiveFlag_TXE(spi) == 0U)
		{
			if (f407_timeout_expired(start, to))
			{
				return MINI_ERR_TIMEOUT;
			}
		}
		LL_SPI_TransmitData8(spi, tx ? tx[i] : 0xFFU);

		while (LL_SPI_IsActiveFlag_RXNE(spi) == 0U)
		{
			if (f407_timeout_expired(start, to))
			{
				return MINI_ERR_TIMEOUT;
			}
		}
		uint8_t val = LL_SPI_ReceiveData8(spi);
		if (rx)
		{
			rx[i] = val;
		}
	}
	return MINI_OK;
}

/**
 * @brief SPI 从机预装载 TX 数据
 * @note  平台内部约定:
 *        - 应做: 支持从机模式时预装发送 FIFO/DMA; 未实现时必须返回 MINI_ERR_NOTSUPP。
 *        - 不应做: 不得阻塞等待主机发起时钟。
 */
mt_err_t hal_spi_slave_queue_tx(struct hal_spi_dev *pdev, const uint8_t *data, size_t len,
				uint32_t timeout_ms)
{
	if (!data || len == 0U)
	{
		return MINI_ERR_INVAL;
	}
	return hal_spi_slave_sync(pdev, data, NULL, len, timeout_ms);
}
