/**
 * @file hal_uart.c
 * @brief CH32V307 UART HAL (基于 WCH SPL ch32v30x_usart / ch32v30x_dma / ch32v30x_gpio)
 * @note  CH32V307 移植要点:
 *        - 仅 USART1 挂载 APB2, USART2/3 与 UART4~8 均挂载 APB1; 帧格式与时钟位由 DTS 直投
 *        - 中断模式 (irqn>=0 且 it_enable!=0) 读路径只消费 rx_fifo; DMA 映射统一走 ch32_hal_dma.h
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
#include "ch32_hal_dma.h"
#include "ch32v30x_gpio.h"
#include "ch32v30x_rcc.h"
#include "ch32v30x_usart.h"
#include "compiler_compat.h"
#include "mini_time.h"
#include "status.h"

#if defined(ESP_PLATFORM)
/* ESP-IDF 构建: 本文件编译为空 — hal_* 由板级组件 (如 hal_esp32s3) 提供 strong
 * 实现, 缺失直接链接报错, 杜绝静默 MINI_ERR_NOTSUPP。非 ESP 构建保留 weak stub 兜底。 */
#else
/**
 * @brief 初始化 UART 主机对象 (uart_bus_host_init 调用, 仅校验与缓存)
 * @note  平台内部约定:
 *        - 应做: host==NULL、cfg==NULL 或 cfg->baud_rate==0 返回 MINI_ERR_INVAL;
 *          缓存 host->uart 与 host->cfg, 置 host->hw_inited=false;
 *          支持重复调用以覆盖恢复配置。
 *        - 不应做: 不得在此配置 GPIO 或使能外设控制器 (硬件初始化推迟到 hal_uart_dev_hw_open)。
 */
MINI_WEAK mt_err_t hal_uart_dev_init(struct hal_uart_bus_host	  *host,
				     const struct hal_uart_config *cfg)
{
	if ((!host || !cfg) || (cfg->baud_rate == 0))
		return MINI_ERR_INVAL;

	if (host->hw_inited)
		(void)hal_uart_dev_hw_close(host);

	host->cfg	 = *cfg;
	host->uart	 = cfg->uart;
	host->hw_inited	 = false;
	host->status	 = 0;
	host->rx_dropped = 0;

	/** 初始化接收 FIFO */
	if (fifo_uni_init(&host->rx_fifo, host->rx_buf, 1, HAL_UART_RX_RING_SIZE) != MINI_OK)
		return MINI_ERR_IO;
	return MINI_OK;
}

/* -------------------------------------------------------------------------- */
/* hw_open 内部辅助                                                            */
/* -------------------------------------------------------------------------- */

/* 外设时钟: 时钟位由 DTS 直投 (vfs-uart 强制解析 uart-clk), 只需按挂载总线
 * 选 APB2/APB1 —— CH32V307 上仅 USART1 在 APB2, USART2/3 与 UART4~8 都在 APB1 */
static void uart_clk_enable(const struct hal_uart_config *cfg)
{
	if (cfg->uart == USART1_BASE)
		RCC_APB2PeriphClockCmd(cfg->uart_clk_periph, ENABLE);
	else
		RCC_APB1PeriphClockCmd(cfg->uart_clk_periph, ENABLE);
}

/* 开引脚时钟并按指定模式配置引脚, af 非 0 时额外做复用重映射 (clk_bus 由 DTS 直投) */
static void uart_pin_apply(const struct hal_uart_pin_cfg *pin, GPIOMode_TypeDef mode)
{
	GPIO_InitTypeDef gpio_init_struct;

	if (pin->clk_bus != 0U)
		RCC_APB2PeriphClockCmd(pin->clk_bus, ENABLE);

	GPIO_StructInit(&gpio_init_struct);
	gpio_init_struct.GPIO_Pin  = pin->pin;
	gpio_init_struct.GPIO_Mode = mode;
	gpio_init_struct.GPIO_Speed =
		(pin->speed >= GPIO_Speed_10MHz && pin->speed <= GPIO_Speed_50MHz)
			? (GPIOSpeed_TypeDef)pin->speed
			: GPIO_Speed_50MHz;
	GPIO_Init((GPIO_TypeDef *)pin->port, &gpio_init_struct);

	/* 重映射位在 AFIO PCFR1/PCFR2, 须先使能 AFIO 时钟 */
	if (pin->af != 0U)
	{
		RCC_APB2PeriphClockCmd(RCC_APB2Periph_AFIO, ENABLE);
		GPIO_PinRemapConfig(pin->af, ENABLE);
	}
}

/* RX 引脚模式: pull 0=浮空(保底), 1=上拉, 2=下拉 (对应 LL_GPIO_PULL_NO/UP/DOWN) */
static GPIOMode_TypeDef uart_rx_pin_mode(const struct hal_uart_pin_cfg *pin)
{
	switch (pin->pull)
	{
	case 1U:
		return GPIO_Mode_IPU;
	case 2U:
		return GPIO_Mode_IPD;
	default:
		return GPIO_Mode_IN_FLOATING;
	}
}

/**
 * @brief 打开 UART 硬件控制器 (uart_bus 打开时调用)
 * @note  平台内部约定:
 *        - 应做: host==NULL 返回 MINI_ERR_INVAL; 开启外设与引脚时钟、配置 TX/RX 复用、
 *          波特率与帧格式并使能控制器 (UE/TE/RE), 置 host->hw_inited=true;
 *          须支持 hw_close 后再次 hw_open 且多路 UART 互不串扰。
 *        - 不应做: 不得在内部额外分配堆内存或覆盖 host->cfg 静态配置。
 */
MINI_WEAK mt_err_t hal_uart_dev_hw_open(struct hal_uart_bus_host *host)
{
	USART_InitTypeDef usart_init_struct;

	if (!host)
		return MINI_ERR_INVAL;
	if (host->hw_inited)
		return MINI_OK; /*已初始化 hal不管引用计数*/
	if ((host->uart == 0U) || (host->cfg.uart_clk_periph == 0U))
		return MINI_ERR_INVAL;

	/*  外设时钟: 时钟位来自 DTS, 由基址决定走 APB2 还是 APB1 */
	uart_clk_enable(&host->cfg);

	/*  引脚复用: TX 复用推挽/开漏(按 output_type, 非 0 为开漏), RX 按 pull 选浮空/上拉/下拉
	 *  (未配置的引脚跳过) */
	if ((host->cfg.tx.port != 0U) && (host->cfg.tx.pin != 0U))
		uart_pin_apply(&host->cfg.tx, (host->cfg.tx.output_type != 0U) ? GPIO_Mode_AF_OD
									       : GPIO_Mode_AF_PP);
	if ((host->cfg.rx.port != 0U) && (host->cfg.rx.pin != 0U))
		uart_pin_apply(&host->cfg.rx, uart_rx_pin_mode(&host->cfg.rx));

	/*  帧格式: DTSI 直投, 0 即为 8N1/无流控; direction 为 0 时默认全双工 */
	USART_StructInit(&usart_init_struct);
	usart_init_struct.USART_BaudRate	    = host->cfg.baud_rate;
	usart_init_struct.USART_WordLength	    = (uint16_t)host->cfg.data_width;
	usart_init_struct.USART_StopBits	    = (uint16_t)host->cfg.stop_bits;
	usart_init_struct.USART_Parity		    = (uint16_t)host->cfg.parity;
	usart_init_struct.USART_HardwareFlowControl = (uint16_t)host->cfg.hw_control;
	usart_init_struct.USART_Mode = (host->cfg.direction != 0U)
					       ? (uint16_t)host->cfg.direction
					       : (uint16_t)(USART_Mode_Tx | USART_Mode_Rx);
	USART_Init((USART_TypeDef *)host->uart, &usart_init_struct);

	/* 使能控制器: TE/RE 已由 USART_Init 按 Mode 写入, 此处补 UE */
	USART_Cmd((USART_TypeDef *)host->uart, ENABLE);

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
MINI_WEAK mt_err_t hal_uart_dev_hw_close(struct hal_uart_bus_host *host)
{
	if (!host)
		return MINI_ERR_INVAL;
	if (!host->hw_inited)
		return MINI_OK; /*未初始化 hal不管引用计数*/
	USART_DMACmd((USART_TypeDef *)host->uart, USART_DMAReq_Tx, DISABLE);
	if ((host->cfg.dma_cfg.dma_enable != 0U) && (host->cfg.dma_cfg.dma_handle != 0U))
	{
		DMA_Channel_TypeDef *chan = ch32_dma_channel(host->cfg.dma_cfg.dma_handle,
							     host->cfg.dma_cfg.dma_stream);
		if (chan != NULL)
			DMA_Cmd(chan, DISABLE);
	}
	USART_Cmd((USART_TypeDef *)host->uart, DISABLE);
	host->hw_inited = false;
	return MINI_OK;
}

/* -------------------------------------------------------------------------- */
/* 收发超时                                                                    */
/* -------------------------------------------------------------------------- */

/* timeout_ms==0 表示不等待 (只做一次就绪检查); 否则按 mini_time_ms 截止时间判定 */
static bool uart_wait_timeout(uint32_t start_ms, uint32_t timeout_ms)
{
	if (timeout_ms == 0U)
		return true;
	return (uint32_t)(mini_time_ms() - start_ms) >= timeout_ms;
}

/**
 * @brief 同步发送数据 (uart_bus 可能会传栈上临时构造的 hal_uart_dev)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 或 pdev->ctlr==NULL 返回 MINI_ERR_INVAL; len==0 直接返回 MINI_OK;
 *          len>0 且 data==NULL 返回 MINI_ERR_INVAL。
 *        - 不应做: 不得长期缓存 pdev 指针 (上层可能传临时栈对象), 应通过 pdev->ctlr 访问主机状态。
 */
MINI_WEAK mt_err_t hal_uart_write(struct hal_uart_dev *pdev, const uint8_t *data, size_t len,
				  uint32_t timeout_ms)
{
	struct hal_uart_bus_host *host;
	USART_TypeDef		 *uart;
	uint32_t		  start_ms;

	if (!pdev || pdev->ctlr == NULL || (len > 0U && data == NULL))
		return MINI_ERR_INVAL;
	if (len == 0U)
		return MINI_OK;

	host	 = pdev->ctlr;
	uart	 = (USART_TypeDef *)host->uart;
	start_ms = mini_time_ms();

	/* 逐字节等 TXE (发送寄存器空) 后写 DR, 整个报文共用一个截止时间 */
	for (size_t i = 0U; i < len; i++)
	{
		while (USART_GetFlagStatus(uart, USART_FLAG_TXE) == RESET)
		{
			if (uart_wait_timeout(start_ms, timeout_ms))
				return MINI_ERR_TIMEOUT;
		}
		USART_SendData(uart, data[i]);
	}

	/* 等末字节移出 (TC), 保证返回时线路上已发完; timeout_ms==0 表示不等待 */
	if (timeout_ms != 0U)
	{
		while (USART_GetFlagStatus(uart, USART_FLAG_TC) == RESET)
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
MINI_WEAK mt_err_t hal_uart_read(struct hal_uart_dev *pdev, uint8_t *data, size_t len,
				 uint32_t timeout_ms)
{
	struct hal_uart_bus_host *host;
	USART_TypeDef		 *uart;
	uint32_t		  start_ms;
	bool			  irq_rx;

	if (!pdev || pdev->ctlr == NULL || (len > 0U && data == NULL))
		return MINI_ERR_INVAL;
	if (len == 0U)
		return MINI_OK;

	host	 = pdev->ctlr;
	uart	 = (USART_TypeDef *)host->uart;
	start_ms = mini_time_ms();
	/* 配了中断号且使能中断模式: 字节由 RXNE ISR 收进 rx_fifo, 本处只消费 fifo;
	 * 否则轮询 RXNE。两条路径都先看 fifo, 不浪费中断模式已缓存的数据。 */
	irq_rx = (host->cfg.irqn >= 0) && (host->cfg.it_enable != 0U);

	for (size_t i = 0U; i < len; i++)
	{
		if (fifo_uni_read_block(&host->rx_fifo, &data[i], 1U, NULL) == BUFF_OK)
			continue;

		if (irq_rx)
		{
			/* 中断模式: 只等 ISR 填 fifo, 不与 ISR 争抢 DR */
			while (fifo_uni_read_block(&host->rx_fifo, &data[i], 1U, NULL) != BUFF_OK)
			{
				if (uart_wait_timeout(start_ms, timeout_ms))
					return MINI_ERR_TIMEOUT;
			}
			continue;
		}

		while (USART_GetFlagStatus(uart, USART_FLAG_RXNE) == RESET)
		{
			if (uart_wait_timeout(start_ms, timeout_ms))
				return MINI_ERR_TIMEOUT;
		}
		data[i] = (uint8_t)USART_ReceiveData(uart);
	}

	return MINI_OK;
}

/* DMA 通道与 AHB 时钟映射统一由 ch32_hal_dma.h 提供 */

/**
 * @brief DMA 发送数据
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 支持 DMA 时发起传输, 未实现时必须返回
 *          MINI_ERR_NOTSUPP (供上层自动回退到同步路径)。
 *        - 不应做: 未实现时不得返回 MINI_ERR_IO 或静默假成功。
 */
MINI_WEAK mt_err_t hal_uart_write_dma(struct hal_uart_dev *pdev, const uint8_t *data, size_t len,
				      uint32_t timeout_ms)
{
	const struct hal_uart_dma_config *dma_cfg;
	struct hal_uart_bus_host	 *host;
	USART_TypeDef			 *uart;
	DMA_Channel_TypeDef		 *chan;
	DMA_InitTypeDef			  dma_init;
	uint32_t			  dma_clk;
	uint32_t			  start_ms;

	if (!pdev || pdev->ctlr == NULL || (len > 0U && data == NULL))
		return MINI_ERR_INVAL;
	if (len == 0U)
		return MINI_OK;

	host	= pdev->ctlr;
	dma_cfg = &host->cfg.dma_cfg;
	if ((dma_cfg->dma_enable == 0U) || (dma_cfg->dma_handle == 0U))
		return MINI_ERR_NOTSUPP; /* 未配置 DMA, 由上层回退同步路径 */
	if (len > 0xFFFFU)
		return MINI_ERR_INVAL; /* DMA 传输计数器 16 位 */

	chan = ch32_dma_channel(dma_cfg->dma_handle, dma_cfg->dma_stream);
	if (chan == NULL)
		return MINI_ERR_INVAL;
	if ((chan->CFGR & DMA_CFGR1_EN) != 0U)
		return MINI_ERR_BUSY; /* 上一次传输尚未结束 */

	dma_clk = ch32_dma_rcc(dma_cfg->dma_handle);
	if (dma_clk != 0U)
		RCC_AHBPeriphClockCmd(dma_clk, ENABLE);

	uart = (USART_TypeDef *)host->uart;
	USART_ClearFlag(uart, USART_FLAG_TC);

	/* 内存 -> USART DATAR: 方向按 dma_direction (0 保底 memory->peripheral);
	 * 外设地址固定/内存递增/非 M2M 是 UART TX 的结构性要求, 不随配置变化 */
	DMA_DeInit(chan);
	DMA_StructInit(&dma_init);
	dma_init.DMA_PeripheralBaseAddr = (uint32_t)(uintptr_t)&uart->DATAR;
	dma_init.DMA_MemoryBaseAddr	= (uint32_t)(uintptr_t)data;
	dma_init.DMA_DIR =
		(dma_cfg->dma_direction != 0U) ? dma_cfg->dma_direction : DMA_DIR_PeripheralDST;
	dma_init.DMA_BufferSize		= (uint32_t)len;
	dma_init.DMA_PeripheralInc	= DMA_PeripheralInc_Disable;
	dma_init.DMA_MemoryInc		= DMA_MemoryInc_Enable;
	dma_init.DMA_PeripheralDataSize = (dma_cfg->dma_periph_data_size != 0U)
						  ? dma_cfg->dma_periph_data_size
						  : DMA_PeripheralDataSize_Byte;
	dma_init.DMA_MemoryDataSize = (dma_cfg->dma_memory_size != 0U) ? dma_cfg->dma_memory_size
								       : DMA_MemoryDataSize_Byte;
	dma_init.DMA_Mode     = (dma_cfg->dma_mode != 0U) ? dma_cfg->dma_mode : DMA_Mode_Normal;
	dma_init.DMA_Priority = dma_cfg->dma_priority; /* LL 与 CH32 位定义一致 */
	dma_init.DMA_M2M      = DMA_M2M_Disable;
	DMA_Init(chan, &dma_init);

	USART_DMACmd(uart, USART_DMAReq_Tx, ENABLE);
	DMA_Cmd(chan, ENABLE);

	/* timeout_ms==0: 纯异步, 起流即返回 (缓冲区须在 DMA 期间保持有效);
	 * 否则有界等 TC, 保证返回时线路上已发完 */
	if (timeout_ms == 0U)
		return MINI_OK;

	start_ms = mini_time_ms();
	while (USART_GetFlagStatus(uart, USART_FLAG_TC) == RESET)
	{
		if (uart_wait_timeout(start_ms, timeout_ms))
			return MINI_ERR_TIMEOUT;
	}

	/* 单次模式传完通道已自动停, 顺手关掉 TX DMA 请求;
	 * 循环模式还在续发, 保留请求, 由 hal_uart_dma_abort 停 */
	if (dma_init.DMA_Mode == DMA_Mode_Normal)
		USART_DMACmd(uart, USART_DMAReq_Tx, DISABLE);

	return MINI_OK;
}

/**
 * @brief 中止 DMA 传输
 * @note  平台内部约定:
 *        - 应做: 支持 DMA 时立即停止流并清理状态; 未实现时必须返回 MINI_ERR_NOTSUPP。
 *        - 不应做: 不得阻塞等待剩余数据发完。
 */
MINI_WEAK mt_err_t hal_uart_dma_abort(struct hal_uart_dev *pdev)
{
	const struct hal_uart_dma_config *dma_cfg;
	struct hal_uart_bus_host	 *host;
	DMA_Channel_TypeDef		 *chan;

	if (!pdev || pdev->ctlr == NULL)
		return MINI_ERR_INVAL;

	host	= pdev->ctlr;
	dma_cfg = &host->cfg.dma_cfg;
	if ((dma_cfg->dma_enable == 0U) || (dma_cfg->dma_handle == 0U))
		return MINI_ERR_NOTSUPP;

	chan = ch32_dma_channel(dma_cfg->dma_handle, dma_cfg->dma_stream);
	if (chan == NULL)
		return MINI_ERR_INVAL;
	if ((chan->CFGR & DMA_CFGR1_EN) == 0U)
		return MINI_ERR_INVAL; /* 没有进行中的传输 */

	/* 先把外设请求禁止再停流, 直接清通道状态, 不等剩余数据发完 */
	USART_DMACmd((USART_TypeDef *)host->uart, USART_DMAReq_Tx, DISABLE);
	DMA_Cmd(chan, DISABLE);
	DMA_DeInit(chan);
	USART_ClearFlag((USART_TypeDef *)host->uart, USART_FLAG_TC);

	return MINI_OK;
}
#endif /* ESP_PLATFORM */
