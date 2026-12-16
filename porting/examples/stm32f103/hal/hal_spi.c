/**
 * @file hal_spi.c
 * @brief STM32F103C8T6 SPI HAL (纯 LL 实现: stm32f1xx_ll_spi.h / ll_dma.h / ll_gpio.h)
 * @note  SPI1 挂载 APB2 (72 MHz), SPI2 挂载 APB1 (36 MHz)。
 *        同时支持轮询、全双工 DMA 同步、DMA 异步非阻塞启动 + poll 收尾与从机模式。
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

#include "f103_hal_common.h"
#include "mini_time.h"
#include "status.h"
#include "stm32f1xx_ll_rcc.h"
#include "stm32f1xx_ll_spi.h"
#include <string.h>

struct spi_async_state
{
	struct hal_spi_dev *owner;
	uint8_t		   *rx_buf;
	size_t		    len;
	hal_spi_callback_t  cb;
	void		   *userdata;
	uint8_t		    dummy_tx;
	uint8_t		    dummy_rx;
	bool		    pending;
};

static struct spi_async_state s_spi_async[HAL_SPI_HOST_MAX];

static struct spi_async_state *spi_async_slot(const struct hal_spi_bus_host *host)
{
	if ((host == NULL) || (host->hw_idx < 0) || (host->hw_idx >= HAL_SPI_HOST_MAX))
		return NULL;
	return &s_spi_async[host->hw_idx];
}

static void spi_clk_enable(uintptr_t spi_base, uint32_t clk_periph)
{
	if (spi_base == SPI1_BASE)
	{
		uint32_t mask = (clk_periph != 0U) ? clk_periph : LL_APB2_GRP1_PERIPH_SPI1;
		LL_APB2_GRP1_EnableClock(mask);
	}
	else
	{
		uint32_t mask = (clk_periph != 0U) ? clk_periph : LL_APB1_GRP1_PERIPH_SPI2;
		LL_APB1_GRP1_EnableClock(mask);
	}
}

static void spi_pin_apply(const struct hal_spi_pin_cfg *pin, uint32_t fallback_mode)
{
	GPIO_TypeDef *port;
	uint32_t      ll_pin;
	uint32_t      mode;

	if ((pin->port == 0U) || (pin->pin == 0U))
		return;

	f103_gpio_enable_clk(pin->port, pin->clk_bus);
	port   = (GPIO_TypeDef *)pin->port;
	ll_pin = f103_gpio_to_ll_pin((uint32_t)pin->pin);
	mode   = (pin->mode != 0U) ? pin->mode : fallback_mode;

	LL_GPIO_SetPinMode(port, ll_pin, mode);
	if ((mode == LL_GPIO_MODE_OUTPUT) || (mode == LL_GPIO_MODE_ALTERNATE))
	{
		LL_GPIO_SetPinSpeed(port, ll_pin,
				    (pin->speed != 0U) ? pin->speed : LL_GPIO_SPEED_FREQ_HIGH);
		LL_GPIO_SetPinOutputType(port, ll_pin,
					 (pin->output_type != 0U) ? LL_GPIO_OUTPUT_OPENDRAIN
								  : LL_GPIO_OUTPUT_PUSHPULL);
	}
	else if (mode == LL_GPIO_MODE_INPUT)
	{
		LL_GPIO_SetPinPull(port, ll_pin,
				   (pin->pull != 0U) ? LL_GPIO_PULL_UP : LL_GPIO_PULL_DOWN);
	}

	if (pin->af != 0U)
		f103_afio_apply_remap(pin->af);
}

static uint32_t spi_calc_prescaler(uintptr_t spi_base, uint32_t target_hz)
{
	LL_RCC_ClocksTypeDef clocks;
	uint32_t	     pclk;
	uint32_t	     div;

	if (target_hz == 0U)
		return LL_SPI_BAUDRATEPRESCALER_DIV16;

	LL_RCC_GetSystemClocksFreq(&clocks);
	pclk = (spi_base == SPI1_BASE) ? clocks.PCLK2_Frequency : clocks.PCLK1_Frequency;
	div  = (pclk + target_hz - 1U) / target_hz;

	if (div <= 2U)
		return LL_SPI_BAUDRATEPRESCALER_DIV2;
	if (div <= 4U)
		return LL_SPI_BAUDRATEPRESCALER_DIV4;
	if (div <= 8U)
		return LL_SPI_BAUDRATEPRESCALER_DIV8;
	if (div <= 16U)
		return LL_SPI_BAUDRATEPRESCALER_DIV16;
	if (div <= 32U)
		return LL_SPI_BAUDRATEPRESCALER_DIV32;
	if (div <= 64U)
		return LL_SPI_BAUDRATEPRESCALER_DIV64;
	if (div <= 128U)
		return LL_SPI_BAUDRATEPRESCALER_DIV128;
	return LL_SPI_BAUDRATEPRESCALER_DIV256;
}

static bool spi_timeout(uint32_t start_ms, uint32_t timeout_ms)
{
	if (timeout_ms == 0U)
		return true;
	return (uint32_t)(mini_time_ms() - start_ms) >= timeout_ms;
}

static void spi_cs_set(const struct hal_spi_device_config *cfg, bool active)
{
	GPIO_TypeDef *port;
	uint32_t      ll_pin;

	if ((cfg->cs_port == 0U) || (cfg->cs_pin < 0))
		return;

	port   = (GPIO_TypeDef *)cfg->cs_port;
	ll_pin = f103_gpio_to_ll_pin((uint32_t)cfg->cs_pin);
	if (active)
		LL_GPIO_ResetOutputPin(port, ll_pin);
	else
		LL_GPIO_SetOutputPin(port, ll_pin);
}

static void spi_apply_device_cfg(struct hal_spi_bus_host	    *host,
				 const struct hal_spi_device_config *dev_cfg)
{
	SPI_TypeDef	  *spi = (SPI_TypeDef *)host->spi;
	LL_SPI_InitTypeDef init;

	if (host->hw_inited && (memcmp(&host->active_cfg, dev_cfg, sizeof(*dev_cfg)) == 0))
		return;

	LL_SPI_Disable(spi);
	LL_SPI_StructInit(&init);
	init.TransferDirection = dev_cfg->transfer_direction;
	init.Mode = (host->cfg.bus_role == HAL_SPI_BUS_ROLE_SLAVE) ? LL_SPI_MODE_SLAVE
								   : LL_SPI_MODE_MASTER;
	init.DataWidth =
		((dev_cfg->data_width == 16U) || (dev_cfg->data_width == LL_SPI_DATAWIDTH_16BIT))
			? LL_SPI_DATAWIDTH_16BIT
			: LL_SPI_DATAWIDTH_8BIT;
	init.ClockPolarity =
		((dev_cfg->mode & 2) != 0) ? LL_SPI_POLARITY_HIGH : LL_SPI_POLARITY_LOW;
	init.ClockPhase	    = ((dev_cfg->mode & 1) != 0) ? LL_SPI_PHASE_2EDGE : LL_SPI_PHASE_1EDGE;
	init.NSS	    = (dev_cfg->nss != 0U) ? dev_cfg->nss : LL_SPI_NSS_SOFT;
	init.BaudRate	    = spi_calc_prescaler(host->spi, dev_cfg->clock_speed_hz);
	init.BitOrder	    = (dev_cfg->bit_order != 0U) ? dev_cfg->bit_order : LL_SPI_MSB_FIRST;
	init.CRCCalculation = (dev_cfg->crc_calculation != 0U) ? LL_SPI_CRCCALCULATION_ENABLE
							       : LL_SPI_CRCCALCULATION_DISABLE;
	init.CRCPoly	    = (dev_cfg->crc_poly != 0U) ? dev_cfg->crc_poly : 7U;
	(void)LL_SPI_Init(spi, &init);

	LL_SPI_Enable(spi);
	host->active_cfg = *dev_cfg;
	host->hw_inited	 = true;
}

static mt_err_t spi_xfer_poll(SPI_TypeDef *spi, const uint8_t *tx, uint8_t *rx, size_t len,
			      uint32_t timeout_ms)
{
	uint32_t start = mini_time_ms();

	for (size_t i = 0U; i < len; i++)
	{
		while (LL_SPI_IsActiveFlag_TXE(spi) == 0U)
		{
			if (spi_timeout(start, timeout_ms))
				return MINI_ERR_TIMEOUT;
		}
		LL_SPI_TransmitData8(spi, (tx != NULL) ? tx[i] : 0xFFU);

		while (LL_SPI_IsActiveFlag_RXNE(spi) == 0U)
		{
			if (spi_timeout(start, timeout_ms))
				return MINI_ERR_TIMEOUT;
		}
		uint8_t b = LL_SPI_ReceiveData8(spi);
		if (rx != NULL)
			rx[i] = b;
	}

	while (LL_SPI_IsActiveFlag_BSY(spi) != 0U)
	{
		if (spi_timeout(start, timeout_ms))
			return MINI_ERR_TIMEOUT;
	}
	return MINI_OK;
}

static void spi_setup_dma_pair(SPI_TypeDef *spi, uint32_t tx_ch, uint32_t rx_ch,
			       const struct hal_spi_dma_config *tx_cfg,
			       const struct hal_spi_dma_config *rx_cfg, const uint8_t *tx_ptr,
			       uint8_t *rx_ptr, bool tx_inc, bool rx_inc, size_t len)
{
	LL_DMA_InitTypeDef dma_init;

	LL_AHB1_GRP1_EnableClock(LL_AHB1_GRP1_PERIPH_DMA1);
	if (LL_SPI_IsActiveFlag_RXNE(spi) != 0U)
		(void)LL_SPI_ReceiveData8(spi);

	LL_DMA_DisableChannel(DMA1, rx_ch);
	LL_DMA_DisableChannel(DMA1, tx_ch);
	f103_dma1_clear_flags(rx_ch);
	f103_dma1_clear_flags(tx_ch);

	LL_DMA_StructInit(&dma_init);
	dma_init.PeriphOrM2MSrcAddress = LL_SPI_DMA_GetRegAddr(spi);
	dma_init.MemoryOrM2MDstAddress = (uint32_t)(uintptr_t)rx_ptr;
	dma_init.Direction	       = LL_DMA_DIRECTION_PERIPH_TO_MEMORY;
	dma_init.Mode		       = LL_DMA_MODE_NORMAL;
	dma_init.PeriphOrM2MSrcIncMode = LL_DMA_PERIPH_NOINCREMENT;
	dma_init.MemoryOrM2MDstIncMode =
		rx_inc ? LL_DMA_MEMORY_INCREMENT : LL_DMA_MEMORY_NOINCREMENT;
	dma_init.PeriphOrM2MSrcDataSize = LL_DMA_PDATAALIGN_BYTE;
	dma_init.MemoryOrM2MDstDataSize = LL_DMA_MDATAALIGN_BYTE;
	dma_init.NbData			= (uint32_t)len;
	dma_init.Priority		= rx_cfg->dma_priority;
	(void)LL_DMA_Init(DMA1, rx_ch, &dma_init);

	LL_DMA_StructInit(&dma_init);
	dma_init.PeriphOrM2MSrcAddress = LL_SPI_DMA_GetRegAddr(spi);
	dma_init.MemoryOrM2MDstAddress = (uint32_t)(uintptr_t)tx_ptr;
	dma_init.Direction	       = LL_DMA_DIRECTION_MEMORY_TO_PERIPH;
	dma_init.Mode		       = LL_DMA_MODE_NORMAL;
	dma_init.PeriphOrM2MSrcIncMode = LL_DMA_PERIPH_NOINCREMENT;
	dma_init.MemoryOrM2MDstIncMode =
		tx_inc ? LL_DMA_MEMORY_INCREMENT : LL_DMA_MEMORY_NOINCREMENT;
	dma_init.PeriphOrM2MSrcDataSize = LL_DMA_PDATAALIGN_BYTE;
	dma_init.MemoryOrM2MDstDataSize = LL_DMA_MDATAALIGN_BYTE;
	dma_init.NbData			= (uint32_t)len;
	dma_init.Priority		= tx_cfg->dma_priority;
	(void)LL_DMA_Init(DMA1, tx_ch, &dma_init);
}

static mt_err_t spi_xfer_dma(struct hal_spi_bus_host *host, const uint8_t *tx, uint8_t *rx,
			     size_t len, uint32_t timeout_ms)
{
	const struct hal_spi_dma_config *tx_cfg = &host->cfg.dma_tx;
	const struct hal_spi_dma_config *rx_cfg = &host->cfg.dma_rx;
	SPI_TypeDef			*spi	= (SPI_TypeDef *)host->spi;
	uint32_t			 tx_ch;
	uint32_t			 rx_ch;
	uint8_t				 dummy_tx = 0xFFU;
	uint8_t				 dummy_rx = 0U;
	uint32_t			 start;

	if ((tx_cfg->dma_enable == 0U) || (rx_cfg->dma_enable == 0U) ||
	    (tx_cfg->dma_handle == 0U) || (rx_cfg->dma_handle == 0U))
		return MINI_ERR_NOTSUPP;
	if (len > 0xFFFFU)
		return MINI_ERR_INVAL;

	tx_ch = f103_dma1_resolve_channel((tx_cfg->dma_channel != 0U) ? tx_cfg->dma_channel
								      : tx_cfg->dma_stream);
	rx_ch = f103_dma1_resolve_channel((rx_cfg->dma_channel != 0U) ? rx_cfg->dma_channel
								      : rx_cfg->dma_stream);
	if ((tx_ch == 0U) || (rx_ch == 0U))
		return MINI_ERR_INVAL;

	spi_setup_dma_pair(spi, tx_ch, rx_ch, tx_cfg, rx_cfg, (tx != NULL) ? tx : &dummy_tx,
			   (rx != NULL) ? rx : &dummy_rx, (tx != NULL), (rx != NULL), len);

	LL_SPI_EnableDMAReq_RX(spi);
	LL_SPI_EnableDMAReq_TX(spi);
	LL_DMA_EnableChannel(DMA1, rx_ch);
	LL_DMA_EnableChannel(DMA1, tx_ch);

	start = mini_time_ms();
	while ((LL_DMA_GetDataLength(DMA1, rx_ch) != 0U) ||
	       (LL_DMA_GetDataLength(DMA1, tx_ch) != 0U) || (LL_SPI_IsActiveFlag_BSY(spi) != 0U))
	{
		if (spi_timeout(start, timeout_ms))
		{
			LL_DMA_DisableChannel(DMA1, tx_ch);
			LL_DMA_DisableChannel(DMA1, rx_ch);
			LL_SPI_DisableDMAReq_TX(spi);
			LL_SPI_DisableDMAReq_RX(spi);
			return MINI_ERR_TIMEOUT;
		}
	}

	LL_DMA_DisableChannel(DMA1, tx_ch);
	LL_DMA_DisableChannel(DMA1, rx_ch);
	LL_SPI_DisableDMAReq_TX(spi);
	LL_SPI_DisableDMAReq_RX(spi);
	return MINI_OK;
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
	if ((host == NULL) || (cfg == NULL) || (cfg->spi == 0U))
		return MINI_ERR_INVAL;

	if (host->hw_inited || (host->ref_count > 0))
		(void)hal_spi_bus_host_deinit(host);

	host->cfg	= *cfg;
	host->spi	= cfg->spi;
	host->hw_idx	= hw_idx;
	host->ref_count = 0;
	host->bus_ready = false;
	host->hw_inited = false;
	(void)memset(&host->active_cfg, 0, sizeof(host->active_cfg));
	return MINI_OK;
}

/**
 * @brief 反初始化 SPI 总线主机对象
 * @note  平台内部约定:
 *        - 应做: host==NULL 返回 MINI_ERR_INVAL; 关闭 SPI 控制器并清 host->bus_ready=false。
 *        - 不应做: 不得在未检查引用时破坏其它未关闭外设的共享总线时钟。
 */
static void spi_abort_async_dma(struct hal_spi_bus_host *host, const struct hal_spi_dev *owner)
{
	struct spi_async_state *st = spi_async_slot(host);

	if ((st == NULL) || !st->pending)
		return;
	if ((owner != NULL) && (st->owner != owner))
		return;

	if ((host->cfg.dma_tx.dma_enable != 0U) && (host->cfg.dma_tx.dma_handle != 0U))
	{
		uint32_t tch = f103_dma1_resolve_channel(
			(host->cfg.dma_tx.dma_channel != 0U) ? host->cfg.dma_tx.dma_channel
							     : host->cfg.dma_tx.dma_stream);
		if (tch != 0U)
		{
			LL_DMA_DisableIT_TC(DMA1, tch);
			LL_DMA_DisableChannel(DMA1, tch);
			f103_dma1_clear_flags(tch);
		}
	}
	if ((host->cfg.dma_rx.dma_enable != 0U) && (host->cfg.dma_rx.dma_handle != 0U))
	{
		uint32_t rch = f103_dma1_resolve_channel(
			(host->cfg.dma_rx.dma_channel != 0U) ? host->cfg.dma_rx.dma_channel
							     : host->cfg.dma_rx.dma_stream);
		if (rch != 0U)
		{
			LL_DMA_DisableIT_TC(DMA1, rch);
			LL_DMA_DisableChannel(DMA1, rch);
			f103_dma1_clear_flags(rch);
		}
	}
	if (host->spi != 0U)
	{
		LL_SPI_DisableDMAReq_TX((SPI_TypeDef *)host->spi);
		LL_SPI_DisableDMAReq_RX((SPI_TypeDef *)host->spi);
	}
	st->pending = false;
	st->owner   = NULL;
	st->cb	    = NULL;
}

mt_err_t hal_spi_bus_host_deinit(struct hal_spi_bus_host *host)
{
	if (host == NULL)
		return MINI_ERR_INVAL;

	spi_abort_async_dma(host, NULL);

	if (host->hw_inited && (host->cfg.irqn >= 0))
		NVIC_DisableIRQ((IRQn_Type)host->cfg.irqn);

	if (host->hw_inited && (host->spi != 0U))
	{
		LL_SPI_DisableDMAReq_TX((SPI_TypeDef *)host->spi);
		LL_SPI_DisableDMAReq_RX((SPI_TypeDef *)host->spi);
		LL_SPI_Disable((SPI_TypeDef *)host->spi);
		(void)LL_SPI_DeInit((SPI_TypeDef *)host->spi);
	}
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
	if ((pdev == NULL) || (host == NULL) || (dev_cfg == NULL))
		return MINI_ERR_INVAL;

	while ((pdev->hw_open > 0) && (pdev->ctlr != NULL))
		(void)hal_spi_dev_hw_close(pdev);

	pdev->ctlr    = host;
	pdev->cfg     = *dev_cfg;
	pdev->hw_open = 0;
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
	struct hal_spi_bus_host *host;

	if ((pdev == NULL) || (pdev->ctlr == NULL))
		return MINI_ERR_INVAL;

	host = pdev->ctlr;
	if (host->ref_count == 0)
	{
		spi_clk_enable(host->spi, host->cfg.spi_clk_periph);
		spi_pin_apply(&host->cfg.sclk, LL_GPIO_MODE_ALTERNATE);
		spi_pin_apply(&host->cfg.mosi, LL_GPIO_MODE_ALTERNATE);
		spi_pin_apply(&host->cfg.miso, LL_GPIO_MODE_FLOATING);

		if ((host->cfg.it_enable != 0U) && (host->cfg.irqn >= 0))
		{
			NVIC_SetPriority((IRQn_Type)host->cfg.irqn, host->cfg.irq_priority);
			NVIC_EnableIRQ((IRQn_Type)host->cfg.irqn);
		}
		host->bus_ready = true;
	}

	if ((pdev->hw_open == 0) && (pdev->cfg.cs_port != 0U) && (pdev->cfg.cs_pin >= 0))
	{
		GPIO_TypeDef *cs_port = (GPIO_TypeDef *)pdev->cfg.cs_port;
		uint32_t      cs_pin  = f103_gpio_to_ll_pin((uint32_t)pdev->cfg.cs_pin);

		f103_gpio_enable_clk(pdev->cfg.cs_port, pdev->cfg.cs_clk_periph);
		LL_GPIO_SetOutputPin(cs_port, cs_pin);
		LL_GPIO_SetPinMode(cs_port, cs_pin, LL_GPIO_MODE_OUTPUT);
		LL_GPIO_SetPinSpeed(cs_port, cs_pin, LL_GPIO_SPEED_FREQ_HIGH);
		LL_GPIO_SetPinOutputType(cs_port, cs_pin, LL_GPIO_OUTPUT_PUSHPULL);
	}

	spi_apply_device_cfg(host, &pdev->cfg);
	host->ref_count++;
	pdev->hw_open++;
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
	struct hal_spi_bus_host *host;

	if ((pdev == NULL) || (pdev->ctlr == NULL))
		return MINI_ERR_INVAL;

	spi_cs_set(&pdev->cfg, false);

	host = pdev->ctlr;
	if (pdev->hw_open <= 0)
		return MINI_OK;

	spi_abort_async_dma(host, pdev);

	pdev->hw_open--;
	if (host->ref_count > 0)
		host->ref_count--;

	if ((host->ref_count == 0) && host->hw_inited)
	{
		if (host->cfg.irqn >= 0)
			NVIC_DisableIRQ((IRQn_Type)host->cfg.irqn);
		LL_SPI_Disable((SPI_TypeDef *)host->spi);
		host->hw_inited = false;
		host->bus_ready = false;
	}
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
	struct hal_spi_bus_host *host;
	bool			 dma_ready;
	mt_err_t		 ret;

	if ((pdev == NULL) || (pdev->ctlr == NULL))
		return MINI_ERR_INVAL;
	if (len == 0U)
		return MINI_OK;

	host = pdev->ctlr;
	spi_apply_device_cfg(host, &pdev->cfg);

	dma_ready = (host->cfg.dma_tx.dma_enable != 0U) && (host->cfg.dma_rx.dma_enable != 0U) &&
		    (host->cfg.dma_tx.dma_handle != 0U) && (host->cfg.dma_rx.dma_handle != 0U);

	if ((xfer_mode == HAL_SPI_XFER_DMA) && !dma_ready)
		return MINI_ERR_NOTSUPP;

	spi_cs_set(&pdev->cfg, true);
	if ((xfer_mode == HAL_SPI_XFER_DMA) || ((xfer_mode == HAL_SPI_XFER_AUTO) && dma_ready))
		ret = spi_xfer_dma(host, tx, rx, len, timeout_ms);
	else
		ret = spi_xfer_poll((SPI_TypeDef *)host->spi, tx, rx, len, timeout_ms);
	spi_cs_set(&pdev->cfg, false);
	return ret;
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
	struct hal_spi_bus_host		*host;
	struct spi_async_state		*st;
	const struct hal_spi_dma_config *tx_cfg;
	const struct hal_spi_dma_config *rx_cfg;
	SPI_TypeDef			*spi;
	uint32_t			 tx_ch;
	uint32_t			 rx_ch;

	if ((pdev == NULL) || (pdev->ctlr == NULL) || (len == 0U) || (len > 0xFFFFU))
		return MINI_ERR_INVAL;

	host = pdev->ctlr;
	st   = spi_async_slot(host);
	if (st == NULL)
		return MINI_ERR_INVAL;
	if (st->pending)
		return MINI_ERR_BUSY;

	tx_cfg = &host->cfg.dma_tx;
	rx_cfg = &host->cfg.dma_rx;
	if ((tx_cfg->dma_enable == 0U) || (rx_cfg->dma_enable == 0U) ||
	    (tx_cfg->dma_handle == 0U) || (rx_cfg->dma_handle == 0U))
		return MINI_ERR_NOTSUPP;

	tx_ch = f103_dma1_resolve_channel((tx_cfg->dma_channel != 0U) ? tx_cfg->dma_channel
								      : tx_cfg->dma_stream);
	rx_ch = f103_dma1_resolve_channel((rx_cfg->dma_channel != 0U) ? rx_cfg->dma_channel
								      : rx_cfg->dma_stream);
	if ((tx_ch == 0U) || (rx_ch == 0U))
		return MINI_ERR_INVAL;

	spi_apply_device_cfg(host, &pdev->cfg);
	spi = (SPI_TypeDef *)host->spi;

	st->owner    = pdev;
	st->rx_buf   = rx;
	st->len	     = len;
	st->cb	     = cb;
	st->userdata = userdata;
	st->dummy_tx = 0xFFU;
	st->dummy_rx = 0U;
	st->pending  = true;

	spi_setup_dma_pair(spi, tx_ch, rx_ch, tx_cfg, rx_cfg, (tx != NULL) ? tx : &st->dummy_tx,
			   (rx != NULL) ? rx : &st->dummy_rx, (tx != NULL), (rx != NULL), len);

	if (host->cfg.it_enable != 0U)
		LL_DMA_EnableIT_TC(DMA1, rx_ch);

	spi_cs_set(&pdev->cfg, true);
	LL_SPI_EnableDMAReq_RX(spi);
	LL_SPI_EnableDMAReq_TX(spi);
	LL_DMA_EnableChannel(DMA1, rx_ch);
	LL_DMA_EnableChannel(DMA1, tx_ch);
	return MINI_OK;
}

/**
 * @brief SPI 轮询等待传输完成
 * @note  平台内部约定:
 *        - 应做: 支持异步/轮询机制时等待完成并释放 CS; 未实现时必须返回 MINI_ERR_NOTSUPP。
 *        - 不应做: 不得在未实现时返回 MINI_OK 假成功。
 */
mt_err_t hal_spi_transfer_poll(struct hal_spi_dev *pdev, uint32_t timeout_ms)
{
	struct hal_spi_bus_host *host;
	struct spi_async_state	*st;
	SPI_TypeDef		*spi;
	uint32_t		 tx_ch;
	uint32_t		 rx_ch;
	uint32_t		 start;

	if ((pdev == NULL) || (pdev->ctlr == NULL))
		return MINI_ERR_INVAL;

	host = pdev->ctlr;
	st   = spi_async_slot(host);
	if (st == NULL)
		return MINI_ERR_INVAL;
	if (!st->pending)
		return MINI_OK;

	spi   = (SPI_TypeDef *)host->spi;
	tx_ch = f103_dma1_resolve_channel((host->cfg.dma_tx.dma_channel != 0U)
						  ? host->cfg.dma_tx.dma_channel
						  : host->cfg.dma_tx.dma_stream);
	rx_ch = f103_dma1_resolve_channel((host->cfg.dma_rx.dma_channel != 0U)
						  ? host->cfg.dma_rx.dma_channel
						  : host->cfg.dma_rx.dma_stream);
	if ((tx_ch == 0U) || (rx_ch == 0U))
		return MINI_ERR_INVAL;

	start = mini_time_ms();
	while ((LL_DMA_GetDataLength(DMA1, rx_ch) != 0U) ||
	       (LL_DMA_GetDataLength(DMA1, tx_ch) != 0U) || (LL_SPI_IsActiveFlag_BSY(spi) != 0U))
	{
		if (timeout_ms == 0U)
			return MINI_ERR_AGAIN;
		if (spi_timeout(start, timeout_ms))
		{
			LL_DMA_DisableChannel(DMA1, tx_ch);
			LL_DMA_DisableChannel(DMA1, rx_ch);
			LL_DMA_DisableIT_TC(DMA1, rx_ch);
			LL_SPI_DisableDMAReq_TX(spi);
			LL_SPI_DisableDMAReq_RX(spi);
			spi_cs_set(&pdev->cfg, false);
			st->pending = false;
			return MINI_ERR_TIMEOUT;
		}
	}

	LL_DMA_DisableChannel(DMA1, tx_ch);
	LL_DMA_DisableChannel(DMA1, rx_ch);
	LL_DMA_DisableIT_TC(DMA1, rx_ch);
	LL_SPI_DisableDMAReq_TX(spi);
	LL_SPI_DisableDMAReq_RX(spi);
	spi_cs_set(&pdev->cfg, false);
	st->pending = false;

	if (st->cb != NULL)
		st->cb(pdev, NULL, st->userdata);

	return MINI_OK;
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
	struct spi_async_state *st;
	mt_err_t		ret;

	if ((pdev == NULL) || (pdev->ctlr == NULL) || (trans_len == NULL))
		return MINI_ERR_INVAL;

	st = spi_async_slot(pdev->ctlr);
	if (st == NULL)
		return MINI_ERR_INVAL;

	ret = hal_spi_transfer_poll(pdev, timeout_ms);
	if (ret != MINI_OK)
		return ret;

	*trans_len = st->len;
	if ((rx_data != NULL) && (st->rx_buf != NULL) && (rx_data != st->rx_buf))
	{
		size_t copy_len = (st->len < rx_cap) ? st->len : rx_cap;
		(void)memcpy(rx_data, st->rx_buf, copy_len);
	}
	return MINI_OK;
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
	if ((pdev == NULL) || (pdev->ctlr == NULL))
		return MINI_ERR_INVAL;
	if (len == 0U)
		return MINI_OK;

	spi_apply_device_cfg(pdev->ctlr, &pdev->cfg);
	return spi_xfer_poll((SPI_TypeDef *)pdev->ctlr->spi, tx, rx, len, timeout_ms);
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
	return hal_spi_slave_sync(pdev, data, NULL, len, timeout_ms);
}
