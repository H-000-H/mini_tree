/**
 * @file hal_uart.c
 * @brief STM32F103C8T6 UART HAL (纯 LL 实现: stm32f1xx_ll_usart.h / ll_dma.h / ll_gpio.h)
 * @note  USART1 挂载 APB2 (72 MHz), USART2 / USART3 挂载 APB1 (36 MHz)。
 *        同时兼容 DTS 传入 LL_USART_* 宏或常规数值 (如 data-width=8, stop-bits=1)。
 *
 * +----------------------------------------------------------------------------------------------+
 * | VFS (vfs-uart.c) DTS -> HAL 字段映射                                                         |
 * +------+---------------------------------------------+-----------------------------------------+
 * | 级别 | DTS 属性                                    | HAL 配置字段                            |
 * +------+---------------------------------------------+-----------------------------------------+
 * | 必选 | uart-base / uart-clk / uart-baud            | cfg.{uart,uart_clk_periph,baud_rate}    |
 * | 必选 | data-width / parity / stop-bits             | cfg.{data_width,parity,stop_bits}       |
 * | 必选 | tx-{port,pin,clk,af} / rx-{port,pin,clk,af} | cfg.tx.* / cfg.rx.*                     |
 * | 可选 | direction / hw-control / oversampling       | cfg.{direction,hw_control,oversampling} |
 * | 可选 | tx/rx-{output-type,speed,mode,pull}         | cfg.{tx,rx}.*                           |
 * | 可选 | irqn / irq-priority / it-enable             | cfg.{irqn,irq_priority,it_enable}       |
 * | 可选 | dma-cfg[15]                                 | cfg.dma_cfg.*                           |
 * +------+---------------------------------------------+-----------------------------------------+
 */

#include "hal_uart.h"

#include "buffer.h"
#include "f103_hal_common.h"
#include "mini_time.h"
#include "status.h"
#include "stm32f1xx_ll_usart.h"

static void uart_clk_enable(const struct hal_uart_config *cfg)
{
	if (cfg->uart == USART1_BASE)
	{
		uint32_t mask = (cfg->uart_clk_periph != 0U) ? cfg->uart_clk_periph
							     : LL_APB2_GRP1_PERIPH_USART1;
		LL_APB2_GRP1_EnableClock(mask);
		return;
	}

	if (cfg->uart_clk_periph != 0U)
	{
		LL_APB1_GRP1_EnableClock(cfg->uart_clk_periph);
	}
	else if (cfg->uart == USART2_BASE)
	{
		LL_APB1_GRP1_EnableClock(LL_APB1_GRP1_PERIPH_USART2);
	}
	else if (cfg->uart == USART3_BASE)
	{
		LL_APB1_GRP1_EnableClock(LL_APB1_GRP1_PERIPH_USART3);
	}
}

static void uart_pin_apply(const struct hal_uart_pin_cfg *pin, bool is_tx)
{
	GPIO_TypeDef *port;
	uint32_t      ll_pin;

	if ((pin->port == 0U) || (pin->pin == 0U))
		return;

	f103_gpio_enable_clk(pin->port, pin->clk_bus);
	port   = (GPIO_TypeDef *)pin->port;
	ll_pin = f103_gpio_to_ll_pin((uint32_t)pin->pin);

	if (is_tx)
	{
		LL_GPIO_SetPinMode(port, ll_pin, LL_GPIO_MODE_ALTERNATE);
		LL_GPIO_SetPinSpeed(port, ll_pin,
				    (pin->speed != 0U) ? pin->speed : LL_GPIO_SPEED_FREQ_HIGH);
		LL_GPIO_SetPinOutputType(port, ll_pin,
					 (pin->output_type != 0U) ? LL_GPIO_OUTPUT_OPENDRAIN
								  : LL_GPIO_OUTPUT_PUSHPULL);
	}
	else
	{
		if (pin->pull == 1U)
		{
			LL_GPIO_SetPinMode(port, ll_pin, LL_GPIO_MODE_INPUT);
			LL_GPIO_SetPinPull(port, ll_pin, LL_GPIO_PULL_UP);
		}
		else if (pin->pull == 2U)
		{
			LL_GPIO_SetPinMode(port, ll_pin, LL_GPIO_MODE_INPUT);
			LL_GPIO_SetPinPull(port, ll_pin, LL_GPIO_PULL_DOWN);
		}
		else
		{
			LL_GPIO_SetPinMode(port, ll_pin, LL_GPIO_MODE_FLOATING);
		}
	}

	if (pin->af != 0U)
		f103_afio_apply_remap(pin->af);
}

static uint32_t uart_resolve_data_width(uint32_t w)
{
	if ((w == 0U) || (w == 8U) || (w == LL_USART_DATAWIDTH_8B))
		return LL_USART_DATAWIDTH_8B;
	if ((w == 9U) || (w == LL_USART_DATAWIDTH_9B))
		return LL_USART_DATAWIDTH_9B;
	return w;
}

static uint32_t uart_resolve_stop_bits(uint32_t s)
{
	if ((s == 0U) || (s == 1U) || (s == LL_USART_STOPBITS_1))
		return LL_USART_STOPBITS_1;
	if ((s == 2U) || (s == LL_USART_STOPBITS_2))
		return LL_USART_STOPBITS_2;
	return s;
}

static uint32_t uart_resolve_parity(uint32_t p)
{
	if ((p == 0U) || (p == LL_USART_PARITY_NONE))
		return LL_USART_PARITY_NONE;
	if (p == 1U)
		return LL_USART_PARITY_ODD;
	if (p == 2U)
		return LL_USART_PARITY_EVEN;
	return p;
}

static bool uart_wait_timeout(uint32_t start_ms, uint32_t timeout_ms)
{
	if (timeout_ms == 0U)
		return true;
	return (uint32_t)(mini_time_ms() - start_ms) >= timeout_ms;
}

/**
 * @brief 初始化 UART 主机对象 (uart_bus_host_init 调用, 仅校验与缓存)
 * @note  平台内部约定:
 *        - 应做: host==NULL、cfg==NULL 或 cfg->baud_rate==0 返回 MINI_ERR_INVAL;
 *          缓存 host->uart 与 host->cfg, 置 host->hw_inited=false;
 *          支持重复调用以覆盖恢复配置。
 *        - 不应做: 不得在此配置 GPIO 或使能外设控制器 (硬件初始化推迟到 hal_uart_dev_hw_open)。
 */
mt_err_t hal_uart_dev_init(struct hal_uart_bus_host *host, const struct hal_uart_config *cfg)
{
	if ((host == NULL) || (cfg == NULL) || (cfg->baud_rate == 0U))
		return MINI_ERR_INVAL;

	if (host->hw_inited)
		(void)hal_uart_dev_hw_close(host);

	host->cfg	 = *cfg;
	host->uart	 = cfg->uart;
	host->hw_inited	 = false;
	host->status	 = 0U;
	host->rx_dropped = 0U;

	if (fifo_uni_init(&host->rx_fifo, host->rx_buf, 1U, HAL_UART_RX_RING_SIZE) != MINI_OK)
		return MINI_ERR_IO;

	return MINI_OK;
}
/**
 * @brief 打开 UART 硬件控制器 (uart_bus 打开时调用)
 * @note  平台内部约定:
 *        - 应做: host==NULL 返回 MINI_ERR_INVAL; 开启外设与引脚时钟、配置 TX/RX 复用、
 *          波特率与帧格式并使能控制器 (UE/TE/RE), 置 host->hw_inited=true;
 *          须支持 hw_close 后再次 hw_open 且多路 UART 互不串扰。
 *        - 不应做: 不得在内部额外分配堆内存或覆盖 host->cfg 静态配置。
 */
mt_err_t hal_uart_dev_hw_open(struct hal_uart_bus_host *host)
{
	USART_TypeDef	    *uart;
	LL_USART_InitTypeDef init;

	if (host == NULL)
		return MINI_ERR_INVAL;
	if (host->hw_inited)
		return MINI_OK;
	if (host->uart == 0U)
		return MINI_ERR_INVAL;

	uart_clk_enable(&host->cfg);
	uart_pin_apply(&host->cfg.tx, true);
	uart_pin_apply(&host->cfg.rx, false);

	uart = (USART_TypeDef *)host->uart;
	LL_USART_Disable(uart);

	LL_USART_StructInit(&init);
	init.BaudRate  = host->cfg.baud_rate;
	init.DataWidth = uart_resolve_data_width(host->cfg.data_width);
	init.StopBits  = uart_resolve_stop_bits(host->cfg.stop_bits);
	init.Parity    = uart_resolve_parity(host->cfg.parity);
	init.TransferDirection =
		(host->cfg.direction != 0U) ? host->cfg.direction : LL_USART_DIRECTION_TX_RX;
	init.HardwareFlowControl = host->cfg.hw_control;
	init.OverSampling	 = LL_USART_OVERSAMPLING_16;
	(void)LL_USART_Init(uart, &init);
	LL_USART_ConfigAsyncMode(uart);

	if ((host->cfg.it_enable != 0U) && (host->cfg.irqn >= 0))
	{
		LL_USART_EnableIT_RXNE(uart);
		NVIC_SetPriority((IRQn_Type)host->cfg.irqn, host->cfg.irq_priority);
		NVIC_EnableIRQ((IRQn_Type)host->cfg.irqn);
	}

	LL_USART_Enable(uart);
	host->hw_inited = true;
	return MINI_OK;
}

/**
 * @brief 关闭 UART 硬件控制器
 * @note  平台内部约定:
 *        - 应做: host==NULL 返回 MINI_ERR_INVAL; 关闭控制器使能位 (如清 CR1) 并置
 *          host->hw_inited=false。
 *        - 不应做: 不得清空 host->cfg 配置快照 (后续重开需复用)。
 */
mt_err_t hal_uart_dev_hw_close(struct hal_uart_bus_host *host)
{
	USART_TypeDef *uart;

	if (host == NULL)
		return MINI_ERR_INVAL;
	if (!host->hw_inited)
		return MINI_OK;

	uart = (USART_TypeDef *)host->uart;
	if (host->cfg.irqn >= 0)
	{
		LL_USART_DisableIT_RXNE(uart);
		NVIC_DisableIRQ((IRQn_Type)host->cfg.irqn);
	}
	LL_USART_DisableDMAReq_TX(uart);
	if ((host->cfg.dma_cfg.dma_enable != 0U) && (host->cfg.dma_cfg.dma_handle != 0U))
	{
		uint32_t ch = f103_dma1_resolve_channel(
			(host->cfg.dma_cfg.dma_channel != 0U) ? host->cfg.dma_cfg.dma_channel
							      : host->cfg.dma_cfg.dma_stream);
		if (ch != 0U)
		{
			LL_DMA_DisableChannel(DMA1, ch);
			f103_dma1_clear_flags(ch);
		}
	}
	LL_USART_Disable(uart);
	host->hw_inited = false;
	return MINI_OK;
}

/**
 * @brief 同步发送数据 (uart_bus 可能会传栈上临时构造的 hal_uart_dev)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 或 pdev->ctlr==NULL 返回 MINI_ERR_INVAL; len==0 直接返回 MINI_OK;
 *          len>0 且 data==NULL 返回 MINI_ERR_INVAL。
 *        - 不应做: 不得长期缓存 pdev 指针 (上层可能传临时栈对象), 应通过 pdev->ctlr 访问主机状态。
 */
mt_err_t hal_uart_write(struct hal_uart_dev *pdev, const uint8_t *data, size_t len,
			uint32_t timeout_ms)
{
	USART_TypeDef *uart;
	uint32_t       start_ms;

	if ((pdev == NULL) || (pdev->ctlr == NULL) || ((len > 0U) && (data == NULL)))
		return MINI_ERR_INVAL;
	if (len == 0U)
		return MINI_OK;

	uart	 = (USART_TypeDef *)pdev->ctlr->uart;
	start_ms = mini_time_ms();

	for (size_t i = 0U; i < len; i++)
	{
		while (LL_USART_IsActiveFlag_TXE(uart) == 0U)
		{
			if (uart_wait_timeout(start_ms, timeout_ms))
				return MINI_ERR_TIMEOUT;
		}
		LL_USART_TransmitData8(uart, data[i]);
	}

	if (timeout_ms != 0U)
	{
		while (LL_USART_IsActiveFlag_TC(uart) == 0U)
		{
			if (uart_wait_timeout(start_ms, timeout_ms))
				return MINI_ERR_TIMEOUT;
		}
	}

	return MINI_OK;
}

/**
 * @brief 同步接收数据 (uart_bus 可能会传栈上临时构造的 hal_uart_dev)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 或 pdev->ctlr==NULL 返回 MINI_ERR_INVAL; len==0 直接返回 MINI_OK;
 *          len>0 且 data==NULL 返回 MINI_ERR_INVAL; 在 timeout_ms 内未收满返回 MINI_ERR_TIMEOUT。
 *        - 不应做: 不得长期缓存 pdev 指针, 也不得在无数据时永久死等忽略 timeout_ms。
 */
mt_err_t hal_uart_read(struct hal_uart_dev *pdev, uint8_t *data, size_t len, uint32_t timeout_ms)
{
	struct hal_uart_bus_host *host;
	USART_TypeDef		 *uart;
	uint32_t		  start_ms;
	bool			  irq_rx;

	if ((pdev == NULL) || (pdev->ctlr == NULL) || ((len > 0U) && (data == NULL)))
		return MINI_ERR_INVAL;
	if (len == 0U)
		return MINI_OK;

	host	 = pdev->ctlr;
	uart	 = (USART_TypeDef *)host->uart;
	start_ms = mini_time_ms();
	irq_rx	 = (host->cfg.irqn >= 0) && (host->cfg.it_enable != 0U);

	for (size_t i = 0U; i < len; i++)
	{
		if (fifo_uni_read_block(&host->rx_fifo, &data[i], 1U, NULL) == BUFF_OK)
			continue;

		if (irq_rx)
		{
			while (fifo_uni_read_block(&host->rx_fifo, &data[i], 1U, NULL) != BUFF_OK)
			{
				if (uart_wait_timeout(start_ms, timeout_ms))
					return MINI_ERR_TIMEOUT;
			}
			continue;
		}

		while (LL_USART_IsActiveFlag_RXNE(uart) == 0U)
		{
			if (uart_wait_timeout(start_ms, timeout_ms))
				return MINI_ERR_TIMEOUT;
		}
		data[i] = LL_USART_ReceiveData8(uart);
	}

	return MINI_OK;
}

/**
 * @brief DMA 发送数据
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 支持 DMA 时发起传输, 未实现时必须返回
 *          MINI_ERR_NOTSUPP (供上层自动回退到同步路径)。
 *        - 不应做: 未实现时不得返回 MINI_ERR_IO 或静默假成功。
 */
mt_err_t hal_uart_write_dma(struct hal_uart_dev *pdev, const uint8_t *data, size_t len,
			    uint32_t timeout_ms)
{
	const struct hal_uart_dma_config *dma_cfg;
	struct hal_uart_bus_host	 *host;
	USART_TypeDef			 *uart;
	uint32_t			  ch;
	LL_DMA_InitTypeDef		  dma_init;
	uint32_t			  start_ms;

	if ((pdev == NULL) || (pdev->ctlr == NULL) || ((len > 0U) && (data == NULL)))
		return MINI_ERR_INVAL;
	if (len == 0U)
		return MINI_OK;

	host	= pdev->ctlr;
	dma_cfg = &host->cfg.dma_cfg;
	if ((dma_cfg->dma_enable == 0U) || (dma_cfg->dma_handle == 0U))
		return MINI_ERR_NOTSUPP;
	if (len > 0xFFFFU)
		return MINI_ERR_INVAL;

	ch = f103_dma1_resolve_channel((dma_cfg->dma_channel != 0U) ? dma_cfg->dma_channel
								    : dma_cfg->dma_stream);
	if (ch == 0U)
		return MINI_ERR_INVAL;
	if (LL_DMA_IsEnabledChannel(DMA1, ch) != 0U)
		return MINI_ERR_BUSY;

	LL_AHB1_GRP1_EnableClock(LL_AHB1_GRP1_PERIPH_DMA1);
	uart = (USART_TypeDef *)host->uart;
	LL_USART_ClearFlag_TC(uart);
	f103_dma1_clear_flags(ch);

	LL_DMA_StructInit(&dma_init);
	dma_init.PeriphOrM2MSrcAddress = LL_USART_DMA_GetRegAddr(uart);
	dma_init.MemoryOrM2MDstAddress = (uint32_t)(uintptr_t)data;
	dma_init.Direction = (dma_cfg->dma_direction != 0U) ? dma_cfg->dma_direction
							    : LL_DMA_DIRECTION_MEMORY_TO_PERIPH;
	dma_init.Mode	   = (dma_cfg->dma_mode != 0U) ? dma_cfg->dma_mode : LL_DMA_MODE_NORMAL;
	dma_init.PeriphOrM2MSrcIncMode	= LL_DMA_PERIPH_NOINCREMENT;
	dma_init.MemoryOrM2MDstIncMode	= LL_DMA_MEMORY_INCREMENT;
	dma_init.PeriphOrM2MSrcDataSize = (dma_cfg->dma_periph_data_size != 0U)
						  ? dma_cfg->dma_periph_data_size
						  : LL_DMA_PDATAALIGN_BYTE;
	dma_init.MemoryOrM2MDstDataSize = (dma_cfg->dma_memory_size != 0U)
						  ? dma_cfg->dma_memory_size
						  : LL_DMA_MDATAALIGN_BYTE;
	dma_init.NbData			= (uint32_t)len;
	dma_init.Priority		= dma_cfg->dma_priority;
	(void)LL_DMA_Init(DMA1, ch, &dma_init);

	LL_USART_EnableDMAReq_TX(uart);
	LL_DMA_EnableChannel(DMA1, ch);

	if (timeout_ms == 0U)
		return MINI_OK;

	start_ms = mini_time_ms();
	while (LL_USART_IsActiveFlag_TC(uart) == 0U)
	{
		if (f103_dma1_is_te(ch) != 0U)
		{
			LL_DMA_DisableChannel(DMA1, ch);
			LL_USART_DisableDMAReq_TX(uart);
			f103_dma1_clear_flags(ch);
			return MINI_ERR_IO;
		}
		if (uart_wait_timeout(start_ms, timeout_ms))
		{
			LL_DMA_DisableChannel(DMA1, ch);
			LL_USART_DisableDMAReq_TX(uart);
			return MINI_ERR_TIMEOUT;
		}
	}

	if (dma_init.Mode == LL_DMA_MODE_NORMAL)
	{
		LL_DMA_DisableChannel(DMA1, ch);
		LL_USART_DisableDMAReq_TX(uart);
	}
	return MINI_OK;
}

/**
 * @brief 中止 DMA 传输
 * @note  平台内部约定:
 *        - 应做: 支持 DMA 时立即停止流并清理状态; 未实现时必须返回 MINI_ERR_NOTSUPP。
 *        - 不应做: 不得阻塞等待剩余数据发完。
 */
mt_err_t hal_uart_dma_abort(struct hal_uart_dev *pdev)
{
	const struct hal_uart_dma_config *dma_cfg;
	struct hal_uart_bus_host	 *host;
	uint32_t			  ch;

	if ((pdev == NULL) || (pdev->ctlr == NULL))
		return MINI_ERR_INVAL;

	host	= pdev->ctlr;
	dma_cfg = &host->cfg.dma_cfg;
	if ((dma_cfg->dma_enable == 0U) || (dma_cfg->dma_handle == 0U))
		return MINI_ERR_NOTSUPP;

	ch = f103_dma1_resolve_channel((dma_cfg->dma_channel != 0U) ? dma_cfg->dma_channel
								    : dma_cfg->dma_stream);
	if (ch == 0U)
		return MINI_ERR_INVAL;
	if (LL_DMA_IsEnabledChannel(DMA1, ch) == 0U)
		return MINI_ERR_INVAL;

	LL_USART_DisableDMAReq_TX((USART_TypeDef *)host->uart);
	LL_DMA_DisableChannel(DMA1, ch);
	f103_dma1_clear_flags(ch);
	LL_USART_ClearFlag_TC((USART_TypeDef *)host->uart);
	return MINI_OK;
}
