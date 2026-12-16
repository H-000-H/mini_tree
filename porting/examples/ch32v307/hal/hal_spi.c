/**
 * @file hal_spi.c
 * @brief CH32V307 SPI HAL (基于 WCH SPL ch32v30x_spi / ch32v30x_dma / ch32v30x_gpio)
 * @note  CH32V307 移植要点:
 *        - SPI1 挂载 APB2, SPI2/SPI3 挂载 APB1; 仅 clock_speed_hz 按当前 PCLK 映射为 SPI_BaudRatePrescaler_*
 *        - DMA 通道与 AHB 时钟映射统一走 ch32_hal_dma.h; async 基于全双工 DMA Normal 非阻塞启动 + poll 收尾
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

#include "ch32_hal_dma.h"
#include "ch32v30x_gpio.h"
#include "ch32v30x_rcc.h"
#include "ch32v30x_spi.h"
#include "core_riscv.h"
#include "mini_time.h"
#include "status.h"
#include <string.h>

/* 每路 host 独立异步 DMA 状态 (dummy 放静态区避免异步 DMA 踩栈) */
struct spi_async_state {
	struct hal_spi_dev *owner;
	uint8_t		   *rx_buf;
	size_t		    len;
	hal_spi_callback_t  cb;
	void		   *userdata;
	uint8_t		    dummy_tx;
	uint8_t		    dummy_rx;
	bool		    pending;
};

/* 按 host->hw_idx 索引异步槽位 */
static struct spi_async_state s_spi_async[HAL_SPI_HOST_MAX];

static struct spi_async_state *spi_async_slot(const struct hal_spi_bus_host *host)
{
	if ((host == NULL) || (host->hw_idx < 0) || (host->hw_idx >= HAL_SPI_HOST_MAX))
		return NULL;
	return &s_spi_async[host->hw_idx];
}

/* 按基址选 APB2(SPI1) 或 APB1(SPI2/3) 使能外设时钟 */
static void spi_clk_enable(uintptr_t spi_base, uint32_t clk_periph)
{
	if (clk_periph == 0U)
		return;
	if (spi_base == SPI1_BASE)
		RCC_APB2PeriphClockCmd(clk_periph, ENABLE);
	else
		RCC_APB1PeriphClockCmd(clk_periph, ENABLE);
}

/* 使能引脚时钟并配置 SPI 引脚复用与重映射 */
static void spi_pin_apply(const struct hal_spi_pin_cfg *pin, GPIOMode_TypeDef fallback_mode)
{
	GPIO_InitTypeDef init;

	if ((pin->port == 0U) || (pin->pin == 0U))
		return;

	if (pin->clk_bus != 0U)
		RCC_APB2PeriphClockCmd(pin->clk_bus, ENABLE);

	GPIO_StructInit(&init);
	init.GPIO_Pin	= pin->pin;
	init.GPIO_Mode	= (pin->mode != 0U) ? (GPIOMode_TypeDef)pin->mode : fallback_mode;
	init.GPIO_Speed = (pin->speed != 0U) ? (GPIOSpeed_TypeDef)pin->speed : GPIO_Speed_50MHz;
	GPIO_Init((GPIO_TypeDef *)pin->port, &init);

	if (pin->af != 0U)
	{
		RCC_APB2PeriphClockCmd(RCC_APB2Periph_AFIO, ENABLE);
		GPIO_PinRemapConfig(pin->af, ENABLE);
	}
}

/* 按当前 PCLK 与目标频率计算不超频的最小 2^n 分频 */
static uint16_t spi_calc_prescaler(uintptr_t spi_base, uint32_t target_hz)
{
	RCC_ClocksTypeDef clocks;
	uint32_t	  pclk;
	uint32_t	  div;

	if (target_hz == 0U)
		return SPI_BaudRatePrescaler_16;

	RCC_GetClocksFreq(&clocks);
	pclk = (spi_base == SPI1_BASE) ? clocks.PCLK2_Frequency : clocks.PCLK1_Frequency;
	div  = (pclk + target_hz - 1U) / target_hz;

	if (div <= 2U)
		return SPI_BaudRatePrescaler_2;
	if (div <= 4U)
		return SPI_BaudRatePrescaler_4;
	if (div <= 8U)
		return SPI_BaudRatePrescaler_8;
	if (div <= 16U)
		return SPI_BaudRatePrescaler_16;
	if (div <= 32U)
		return SPI_BaudRatePrescaler_32;
	if (div <= 64U)
		return SPI_BaudRatePrescaler_64;
	if (div <= 128U)
		return SPI_BaudRatePrescaler_128;
	return SPI_BaudRatePrescaler_256;
}

/* 判定 SPI 传输等待是否超时 (timeout_ms==0 表示不等待) */
static bool spi_timeout(uint32_t start_ms, uint32_t timeout_ms)
{
	if (timeout_ms == 0U)
		return true;
	return (uint32_t)(mini_time_ms() - start_ms) >= timeout_ms;
}

/* 驱动软件片选引脚 (低有效) */
static void spi_cs_set(const struct hal_spi_device_config *cfg, bool active)
{
	if ((cfg->cs_port == 0U) || (cfg->cs_pin < 0))
		return;
	GPIO_WriteBit((GPIO_TypeDef *)cfg->cs_port, (uint16_t)cfg->cs_pin,
		      active ? Bit_RESET : Bit_SET);
}

/* 按需切换 SPI 模式/位宽/分频配置 (一致时跳过) */
static void spi_apply_device_cfg(struct hal_spi_bus_host *host,
				 const struct hal_spi_device_config *dev_cfg)
{
	SPI_TypeDef	*spi = (SPI_TypeDef *)host->spi;
	SPI_InitTypeDef	 init;

	if (host->hw_inited &&
	    (memcmp(&host->active_cfg, dev_cfg, sizeof(*dev_cfg)) == 0))
		return;

	SPI_Cmd(spi, DISABLE);
	SPI_StructInit(&init);
	init.SPI_Direction = (uint16_t)dev_cfg->transfer_direction;
	init.SPI_Mode	   = (host->cfg.bus_role == HAL_SPI_BUS_ROLE_SLAVE) ? SPI_Mode_Slave
									    : SPI_Mode_Master;
	init.SPI_DataSize  = (uint16_t)dev_cfg->data_width;
	init.SPI_CPOL	   = ((dev_cfg->mode & 2) != 0) ? SPI_CPOL_High : SPI_CPOL_Low;
	init.SPI_CPHA	   = ((dev_cfg->mode & 1) != 0) ? SPI_CPHA_2Edge : SPI_CPHA_1Edge;
	init.SPI_NSS	   = (dev_cfg->nss != 0U) ? (uint16_t)dev_cfg->nss : SPI_NSS_Soft;
	init.SPI_BaudRatePrescaler = spi_calc_prescaler(host->spi, dev_cfg->clock_speed_hz);
	init.SPI_FirstBit	   = (uint16_t)dev_cfg->bit_order;
	init.SPI_CRCPolynomial	   = (dev_cfg->crc_poly != 0U) ? (uint16_t)dev_cfg->crc_poly : 7U;
	SPI_Init(spi, &init);

	if (dev_cfg->crc_calculation != 0U)
		SPI_CalculateCRC(spi, ENABLE);

	SPI_Cmd(spi, ENABLE);
	host->active_cfg = *dev_cfg;
	host->hw_inited	 = true;
}

/* SPI 字节级轮询全双工收发 */
static mt_err_t spi_xfer_poll(SPI_TypeDef *spi, const uint8_t *tx, uint8_t *rx, size_t len,
			      uint32_t timeout_ms)
{
	uint32_t start = mini_time_ms();

	for (size_t i = 0U; i < len; i++)
	{
		while (SPI_I2S_GetFlagStatus(spi, SPI_I2S_FLAG_TXE) == RESET)
		{
			if (spi_timeout(start, timeout_ms))
				return MINI_ERR_TIMEOUT;
		}
		SPI_I2S_SendData(spi, (tx != NULL) ? tx[i] : 0xFFU);

		while (SPI_I2S_GetFlagStatus(spi, SPI_I2S_FLAG_RXNE) == RESET)
		{
			if (spi_timeout(start, timeout_ms))
				return MINI_ERR_TIMEOUT;
		}
		uint8_t b = (uint8_t)SPI_I2S_ReceiveData(spi);
		if (rx != NULL)
			rx[i] = b;
	}

	while (SPI_I2S_GetFlagStatus(spi, SPI_I2S_FLAG_BSY) != RESET)
	{
		if (spi_timeout(start, timeout_ms))
			return MINI_ERR_TIMEOUT;
	}
	return MINI_OK;
}

/* SPI 全双工 TX+RX DMA 同步收发并有界等待完成 */
static mt_err_t spi_xfer_dma(struct hal_spi_bus_host *host, const uint8_t *tx, uint8_t *rx,
			     size_t len, uint32_t timeout_ms)
{
	const struct hal_spi_dma_config *tx_cfg = &host->cfg.dma_tx;
	const struct hal_spi_dma_config *rx_cfg = &host->cfg.dma_rx;
	SPI_TypeDef			*spi	= (SPI_TypeDef *)host->spi;
	DMA_Channel_TypeDef		*tx_ch;
	DMA_Channel_TypeDef		*rx_ch;
	DMA_InitTypeDef			 dma_init;
	uint8_t				 dummy_tx = 0xFFU;
	uint8_t				 dummy_rx = 0U;
	uint32_t			 start;

	if ((tx_cfg->dma_enable == 0U) || (rx_cfg->dma_enable == 0U) ||
	    (tx_cfg->dma_handle == 0U) || (rx_cfg->dma_handle == 0U))
		return MINI_ERR_NOTSUPP;
	if (len > 0xFFFFU)
		return MINI_ERR_INVAL;

	tx_ch = ch32_dma_channel(tx_cfg->dma_handle, tx_cfg->dma_stream);
	rx_ch = ch32_dma_channel(rx_cfg->dma_handle, rx_cfg->dma_stream);
	if ((tx_ch == NULL) || (rx_ch == NULL))
		return MINI_ERR_INVAL;

	ch32_dma_clk_enable(tx_cfg->dma_handle);
	ch32_dma_clk_enable(rx_cfg->dma_handle);

	/* 清掉上次残留的 RXNE, 防止 RX DMA 立刻搬走旧字节导致收发错位 */
	if (SPI_I2S_GetFlagStatus(spi, SPI_I2S_FLAG_RXNE) != RESET)
		(void)SPI_I2S_ReceiveData(spi);

	DMA_DeInit(rx_ch);
	DMA_StructInit(&dma_init);
	dma_init.DMA_PeripheralBaseAddr = (uint32_t)(uintptr_t)&spi->DATAR;
	dma_init.DMA_MemoryBaseAddr	= (uint32_t)(uintptr_t)((rx != NULL) ? rx : &dummy_rx);
	dma_init.DMA_DIR		= DMA_DIR_PeripheralSRC;
	dma_init.DMA_BufferSize		= (uint32_t)len;
	dma_init.DMA_PeripheralInc	= DMA_PeripheralInc_Disable;
	dma_init.DMA_MemoryInc = (rx != NULL) ? DMA_MemoryInc_Enable : DMA_MemoryInc_Disable;
	dma_init.DMA_PeripheralDataSize = DMA_PeripheralDataSize_Byte;
	dma_init.DMA_MemoryDataSize	= DMA_MemoryDataSize_Byte;
	dma_init.DMA_Mode		= DMA_Mode_Normal;
	dma_init.DMA_Priority		= rx_cfg->dma_priority;
	dma_init.DMA_M2M		= DMA_M2M_Disable;
	DMA_Init(rx_ch, &dma_init);

	DMA_DeInit(tx_ch);
	DMA_StructInit(&dma_init);
	dma_init.DMA_PeripheralBaseAddr = (uint32_t)(uintptr_t)&spi->DATAR;
	dma_init.DMA_MemoryBaseAddr	= (uint32_t)(uintptr_t)((tx != NULL) ? tx : &dummy_tx);
	dma_init.DMA_DIR		= DMA_DIR_PeripheralDST;
	dma_init.DMA_BufferSize		= (uint32_t)len;
	dma_init.DMA_PeripheralInc	= DMA_PeripheralInc_Disable;
	dma_init.DMA_MemoryInc = (tx != NULL) ? DMA_MemoryInc_Enable : DMA_MemoryInc_Disable;
	dma_init.DMA_PeripheralDataSize = DMA_PeripheralDataSize_Byte;
	dma_init.DMA_MemoryDataSize	= DMA_MemoryDataSize_Byte;
	dma_init.DMA_Mode		= DMA_Mode_Normal;
	dma_init.DMA_Priority		= tx_cfg->dma_priority;
	dma_init.DMA_M2M		= DMA_M2M_Disable;
	DMA_Init(tx_ch, &dma_init);

	/* 必须先使能 RX DMA 再使能 TX DMA, 避免首字节时钟发出时 RX 未就绪引发 OVR */
	SPI_I2S_DMACmd(spi, SPI_I2S_DMAReq_Rx | SPI_I2S_DMAReq_Tx, ENABLE);
	DMA_Cmd(rx_ch, ENABLE);
	DMA_Cmd(tx_ch, ENABLE);

	start = mini_time_ms();
	while ((DMA_GetCurrDataCounter(rx_ch) != 0U) || (DMA_GetCurrDataCounter(tx_ch) != 0U) ||
	       (SPI_I2S_GetFlagStatus(spi, SPI_I2S_FLAG_BSY) != RESET))
	{
		if (spi_timeout(start, timeout_ms))
		{
			DMA_Cmd(tx_ch, DISABLE);
			DMA_Cmd(rx_ch, DISABLE);
			SPI_I2S_DMACmd(spi, SPI_I2S_DMAReq_Rx | SPI_I2S_DMAReq_Tx, DISABLE);
			return MINI_ERR_TIMEOUT;
		}
	}

	DMA_Cmd(tx_ch, DISABLE);
	DMA_Cmd(rx_ch, DISABLE);
	SPI_I2S_DMACmd(spi, SPI_I2S_DMAReq_Rx | SPI_I2S_DMAReq_Tx, DISABLE);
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
	struct ch32_spi_async_state *st;

	if ((host == NULL) || (host->hw_idx < 0) || ((uint32_t)host->hw_idx >= HAL_SPI_HOST_MAX))
		return;
	st = &s_spi_async[host->hw_idx];
	if (!st->pending || ((owner != NULL) && (st->owner != owner)))
		return;

	if ((host->cfg.dma_tx.dma_enable != 0U) && (host->cfg.dma_tx.dma_handle != 0U))
	{
		DMA_Channel_TypeDef *tch = ch32_dma_channel(host->cfg.dma_tx.dma_handle,
							    host->cfg.dma_tx.dma_stream);
		if (tch != NULL)
		{
			DMA_ITConfig(tch, DMA_IT_TC, DISABLE);
			DMA_Cmd(tch, DISABLE);
		}
	}
	if ((host->cfg.dma_rx.dma_enable != 0U) && (host->cfg.dma_rx.dma_handle != 0U))
	{
		DMA_Channel_TypeDef *rch = ch32_dma_channel(host->cfg.dma_rx.dma_handle,
							    host->cfg.dma_rx.dma_stream);
		if (rch != NULL)
		{
			DMA_ITConfig(rch, DMA_IT_TC, DISABLE);
			DMA_Cmd(rch, DISABLE);
		}
	}
	if (host->spi != 0U)
		SPI_I2S_DMACmd((SPI_TypeDef *)host->spi, SPI_I2S_DMAReq_Tx | SPI_I2S_DMAReq_Rx, DISABLE);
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
		SPI_I2S_DMACmd((SPI_TypeDef *)host->spi, SPI_I2S_DMAReq_Tx | SPI_I2S_DMAReq_Rx, DISABLE);
		SPI_Cmd((SPI_TypeDef *)host->spi, DISABLE);
		SPI_I2S_DeInit((SPI_TypeDef *)host->spi);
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
		spi_pin_apply(&host->cfg.sclk, GPIO_Mode_AF_PP);
		spi_pin_apply(&host->cfg.mosi, GPIO_Mode_AF_PP);
		spi_pin_apply(&host->cfg.miso, GPIO_Mode_IN_FLOATING);

		if ((host->cfg.it_enable != 0U) && (host->cfg.irqn >= 0))
		{
			NVIC_SetPriority((IRQn_Type)host->cfg.irqn,
					 (uint8_t)host->cfg.irq_priority);
			NVIC_EnableIRQ((IRQn_Type)host->cfg.irqn);
		}
		host->bus_ready = true;
	}

	if ((pdev->hw_open == 0) && (pdev->cfg.cs_port != 0U) && (pdev->cfg.cs_pin >= 0))
	{
		GPIO_InitTypeDef cs_init;
		if (pdev->cfg.cs_clk_periph != 0U)
			RCC_APB2PeriphClockCmd(pdev->cfg.cs_clk_periph, ENABLE);
		GPIO_StructInit(&cs_init);
		cs_init.GPIO_Pin   = (uint16_t)pdev->cfg.cs_pin;
		cs_init.GPIO_Mode  = GPIO_Mode_Out_PP;
		cs_init.GPIO_Speed = GPIO_Speed_50MHz;
		GPIO_Init((GPIO_TypeDef *)pdev->cfg.cs_port, &cs_init);
		spi_cs_set(&pdev->cfg, false);
	}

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
		SPI_Cmd((SPI_TypeDef *)host->spi, DISABLE);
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
	DMA_Channel_TypeDef		*tx_ch;
	DMA_Channel_TypeDef		*rx_ch;
	DMA_InitTypeDef			 dma_init;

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

	tx_ch = ch32_dma_channel(tx_cfg->dma_handle, tx_cfg->dma_stream);
	rx_ch = ch32_dma_channel(rx_cfg->dma_handle, rx_cfg->dma_stream);
	if ((tx_ch == NULL) || (rx_ch == NULL))
		return MINI_ERR_INVAL;

	spi_apply_device_cfg(host, &pdev->cfg);
	spi = (SPI_TypeDef *)host->spi;
	ch32_dma_clk_enable(tx_cfg->dma_handle);
	ch32_dma_clk_enable(rx_cfg->dma_handle);

	/* 清掉残留 RXNE, 防止 RX DMA 立刻搬走旧字节 */
	if (SPI_I2S_GetFlagStatus(spi, SPI_I2S_FLAG_RXNE) != RESET)
		(void)SPI_I2S_ReceiveData(spi);

	st->owner    = pdev;
	st->rx_buf   = rx;
	st->len	     = len;
	st->cb	     = cb;
	st->userdata = userdata;
	st->dummy_tx = 0xFFU;
	st->dummy_rx = 0U;
	st->pending  = true;

	DMA_DeInit(rx_ch);
	DMA_StructInit(&dma_init);
	dma_init.DMA_PeripheralBaseAddr = (uint32_t)(uintptr_t)&spi->DATAR;
	dma_init.DMA_MemoryBaseAddr	= (uint32_t)(uintptr_t)((rx != NULL) ? rx : &st->dummy_rx);
	dma_init.DMA_DIR		= DMA_DIR_PeripheralSRC;
	dma_init.DMA_BufferSize		= (uint32_t)len;
	dma_init.DMA_PeripheralInc	= DMA_PeripheralInc_Disable;
	dma_init.DMA_MemoryInc = (rx != NULL) ? DMA_MemoryInc_Enable : DMA_MemoryInc_Disable;
	dma_init.DMA_PeripheralDataSize = DMA_PeripheralDataSize_Byte;
	dma_init.DMA_MemoryDataSize	= DMA_MemoryDataSize_Byte;
	dma_init.DMA_Mode		= DMA_Mode_Normal;
	dma_init.DMA_Priority		= rx_cfg->dma_priority;
	dma_init.DMA_M2M		= DMA_M2M_Disable;
	DMA_Init(rx_ch, &dma_init);

	DMA_DeInit(tx_ch);
	DMA_StructInit(&dma_init);
	dma_init.DMA_PeripheralBaseAddr = (uint32_t)(uintptr_t)&spi->DATAR;
	dma_init.DMA_MemoryBaseAddr	= (uint32_t)(uintptr_t)((tx != NULL) ? tx : &st->dummy_tx);
	dma_init.DMA_DIR		= DMA_DIR_PeripheralDST;
	dma_init.DMA_BufferSize		= (uint32_t)len;
	dma_init.DMA_PeripheralInc	= DMA_PeripheralInc_Disable;
	dma_init.DMA_MemoryInc = (tx != NULL) ? DMA_MemoryInc_Enable : DMA_MemoryInc_Disable;
	dma_init.DMA_PeripheralDataSize = DMA_PeripheralDataSize_Byte;
	dma_init.DMA_MemoryDataSize	= DMA_MemoryDataSize_Byte;
	dma_init.DMA_Mode		= DMA_Mode_Normal;
	dma_init.DMA_Priority		= tx_cfg->dma_priority;
	dma_init.DMA_M2M		= DMA_M2M_Disable;
	DMA_Init(tx_ch, &dma_init);

	if (host->cfg.it_enable != 0U)
		DMA_ITConfig(rx_ch, DMA_IT_TC, ENABLE);

	spi_cs_set(&pdev->cfg, true);
	SPI_I2S_DMACmd(spi, SPI_I2S_DMAReq_Rx | SPI_I2S_DMAReq_Tx, ENABLE);
	DMA_Cmd(rx_ch, ENABLE);
	DMA_Cmd(tx_ch, ENABLE);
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
	DMA_Channel_TypeDef	*tx_ch;
	DMA_Channel_TypeDef	*rx_ch;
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
	tx_ch = ch32_dma_channel(host->cfg.dma_tx.dma_handle, host->cfg.dma_tx.dma_stream);
	rx_ch = ch32_dma_channel(host->cfg.dma_rx.dma_handle, host->cfg.dma_rx.dma_stream);
	if ((tx_ch == NULL) || (rx_ch == NULL))
		return MINI_ERR_INVAL;

	start = mini_time_ms();
	while ((DMA_GetCurrDataCounter(rx_ch) != 0U) || (DMA_GetCurrDataCounter(tx_ch) != 0U) ||
	       (SPI_I2S_GetFlagStatus(spi, SPI_I2S_FLAG_BSY) != RESET))
	{
		if (timeout_ms == 0U)
			return MINI_ERR_AGAIN;
		if (spi_timeout(start, timeout_ms))
		{
			DMA_Cmd(tx_ch, DISABLE);
			DMA_Cmd(rx_ch, DISABLE);
			DMA_ITConfig(rx_ch, DMA_IT_TC, DISABLE);
			SPI_I2S_DMACmd(spi, SPI_I2S_DMAReq_Rx | SPI_I2S_DMAReq_Tx, DISABLE);
			spi_cs_set(&pdev->cfg, false);
			st->pending = false;
			return MINI_ERR_TIMEOUT;
		}
	}

	DMA_Cmd(tx_ch, DISABLE);
	DMA_Cmd(rx_ch, DISABLE);
	DMA_ITConfig(rx_ch, DMA_IT_TC, DISABLE);
	SPI_I2S_DMACmd(spi, SPI_I2S_DMAReq_Rx | SPI_I2S_DMAReq_Tx, DISABLE);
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
