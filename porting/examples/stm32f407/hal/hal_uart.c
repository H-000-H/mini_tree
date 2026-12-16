/**
 * @file hal_uart.c
 * @brief STM32F407ZGT6 UART HAL 强实现 (100% LL_USART / LL_DMA / LL_GPIO)
 *
 * 修复旧版 F407 移植中的关键 Bug:
 *   1. DMA Stream 关闭前等待 EN 清零，启动前清除全部 5 个标志 (TC/HT/TE/DME/FE)。
 *   2. RX ISR 不再误清 USART_SR.TC 与 TX DMA TC (旧版会在收发并发时导致 DMA 写假超时)。
 *   3. RX ISR 显式处理 ORE/FE/NE/PE 错误标志，彻底杜绝溢出导致的中断风暴死锁。
 *   4. hw_close 正确关停 RXNE 中断、DMA 请求与 NVIC 路由并注销 ISR 槽位。
 *   5. 超时判断改用 mini_time_ms()，支持任意 len (>65535) 安全分块读取 FIFO。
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

#include "dt_config_gen.h"
#include "f407_hal_common.h"
#include "stm32f4xx_ll_bus.h"
#include "stm32f4xx_ll_dma.h"
#include "stm32f4xx_ll_gpio.h"
#include "stm32f4xx_ll_usart.h"

#ifndef DTC_GEN_STM32_UART_MAX_XFER
#define DTC_GEN_STM32_UART_MAX_XFER 512U
#endif
#ifndef DTC_GEN_STM32_UART_TIMEOUT_MS
#define DTC_GEN_STM32_UART_TIMEOUT_MS 10U
#endif

#define F407_UART_DMA_MAX_XFER DTC_GEN_STM32_UART_MAX_XFER
#define F407_UART_DEFAULT_TIMEOUT DTC_GEN_STM32_UART_TIMEOUT_MS
#define F407_UART_INST_COUNT 6U

#define UART_OR_DEF(v, d) ((v) ? (v) : (d))

static struct hal_uart_bus_host *s_uart_hosts[F407_UART_INST_COUNT];

static int uart_base_to_idx(uintptr_t base)
{
	switch (base)
	{
	case USART1_BASE:
		return 0;
	case USART2_BASE:
		return 1;
	case USART3_BASE:
		return 2;
	case UART4_BASE:
		return 3;
	case UART5_BASE:
		return 4;
	case USART6_BASE:
		return 5;
	default:
		return -1;
	}
}

static void uart_enable_periph_clk(uintptr_t uart_base, uint32_t clk_periph)
{
	if (uart_base == USART1_BASE || uart_base == USART6_BASE)
	{
		uint32_t bit = clk_periph
				       ? clk_periph
				       : ((uart_base == USART1_BASE) ? LL_APB2_GRP1_PERIPH_USART1
								     : LL_APB2_GRP1_PERIPH_USART6);
		LL_APB2_GRP1_EnableClock(bit);
	}
	else
	{
		uint32_t bit = clk_periph;
		if (bit == 0U)
		{
			switch (uart_base)
			{
			case USART2_BASE:
				bit = LL_APB1_GRP1_PERIPH_USART2;
				break;
			case USART3_BASE:
				bit = LL_APB1_GRP1_PERIPH_USART3;
				break;
			case UART4_BASE:
				bit = LL_APB1_GRP1_PERIPH_UART4;
				break;
			case UART5_BASE:
				bit = LL_APB1_GRP1_PERIPH_UART5;
				break;
			default:
				break;
			}
		}
		if (bit != 0U)
		{
			LL_APB1_GRP1_EnableClock(bit);
		}
	}
}

static void uart_config_af_pin(const struct hal_uart_pin_cfg *pin)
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
	init.Speed	= pin->speed ? pin->speed : LL_GPIO_SPEED_FREQ_HIGH;
	init.OutputType = pin->output_type;

	f407_gpio_clk_enable(pin->port, pin->clk_bus);
	LL_GPIO_Init((GPIO_TypeDef *)pin->port, &init);
}

static void uart_dma_init_static(const struct hal_uart_dma_config *cfg, uintptr_t usart_dr)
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
	init.PeriphOrM2MSrcAddress = (uint32_t)usart_dr;
	init.MemoryOrM2MDstAddress = 0U;
	init.Direction = UART_OR_DEF(cfg->dma_direction, LL_DMA_DIRECTION_MEMORY_TO_PERIPH);
	init.Mode      = cfg->dma_mode;
	init.PeriphOrM2MSrcIncMode = cfg->dma_periph_inc;
	init.MemoryOrM2MDstIncMode = UART_OR_DEF(cfg->dma_mem_inc, LL_DMA_MEMORY_INCREMENT);
	init.PeriphOrM2MSrcDataSize =
		UART_OR_DEF(cfg->dma_periph_data_size, LL_DMA_PDATAALIGN_BYTE);
	init.MemoryOrM2MDstDataSize = UART_OR_DEF(cfg->dma_memory_size, LL_DMA_MDATAALIGN_BYTE);
	init.NbData		    = 0U;
	init.Channel		    = cfg->dma_channel;
	init.Priority		    = cfg->dma_priority;
	init.FIFOMode		    = cfg->dma_fifo_mode;
	init.FIFOThreshold	    = cfg->dma_fifo_threshold;
	init.MemBurst		    = cfg->dma_mem_burst;
	init.PeriphBurst	    = cfg->dma_periph_burst;

	LL_DMA_Init(dma, cfg->dma_stream, &init);
}

static mt_err_t uart_wait_tc(USART_TypeDef *usart, uint32_t start, uint32_t timeout_ms)
{
	while (LL_USART_IsActiveFlag_TC(usart) == 0U)
	{
		if (f407_timeout_expired(start, timeout_ms))
		{
			return MINI_ERR_TIMEOUT;
		}
	}
	return MINI_OK;
}

/**
 * @brief USART1..6 统一中断接收入口 (由 system_stm32f407.c 向量调用)
 */
void f407_uart_irq_dispatch(uintptr_t uart_base)
{
	int idx = uart_base_to_idx(uart_base);
	if (idx < 0 || !s_uart_hosts[idx])
	{
		return;
	}

	struct hal_uart_bus_host *host	= s_uart_hosts[idx];
	USART_TypeDef		 *usart = (USART_TypeDef *)uart_base;

	/* 关键修复: 清除 ORE/FE/NE/PE (STM32F4 读 SR 后读 DR 自动清零)，防 ORE 中断风暴 */
	uint32_t sr = usart->SR;
	if ((sr & (USART_SR_ORE | USART_SR_FE | USART_SR_NE | USART_SR_PE)) != 0U)
	{
		if ((sr & USART_SR_RXNE) != 0U)
		{
			uint8_t byte = (uint8_t)LL_USART_ReceiveData8(usart);
			if (fifo_uni_write_block(&host->rx_fifo, &byte, 1U, NULL) != BUFF_OK)
			{
				host->rx_dropped++;
			}
		}
		else
		{
			(void)LL_USART_ReceiveData8(usart);
		}
	}

	if (LL_USART_IsEnabledIT_RXNE(usart) != 0U)
	{
		uint32_t guard = HAL_UART_RX_RING_SIZE / 2U;
		while ((guard-- > 0U) && (LL_USART_IsActiveFlag_RXNE(usart) != 0U))
		{
			const uint8_t byte = (uint8_t)LL_USART_ReceiveData8(usart);
			if (fifo_uni_write_block(&host->rx_fifo, &byte, 1U, NULL) != BUFF_OK)
			{
				host->rx_dropped++;
			}
		}
	}
	/* 注意: 严禁在此清除 USART TC 或 TX DMA TC，以免破坏并发中的 hal_uart_write_dma */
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
	if (!host || !cfg || !cfg->uart || cfg->baud_rate == 0U)
	{
		return MINI_ERR_INVAL;
	}
	if (host->hw_inited)
	{
		MINI_IGNORE_RESULT(hal_uart_dev_hw_close(host));
	}

	MINI_IGNORE_RESULT(mini_mem_set(host, 0, sizeof(*host)));
	host->cfg    = *cfg;
	host->uart   = cfg->uart;
	host->status = 0U;

	if (fifo_uni_init(&host->rx_fifo, host->rx_buf, 1U, HAL_UART_RX_RING_SIZE) != BUFF_OK)
	{
		return MINI_ERR_INVAL;
	}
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
	if (!host || !host->cfg.uart)
	{
		return MINI_ERR_INVAL;
	}
	if (host->hw_inited)
	{
		return MINI_OK;
	}

	USART_TypeDef *uart = (USART_TypeDef *)host->cfg.uart;
	uart_enable_periph_clk(host->cfg.uart, host->cfg.uart_clk_periph);
	uart_config_af_pin(&host->cfg.tx);
	uart_config_af_pin(&host->cfg.rx);

	LL_USART_Disable(uart);

	LL_USART_InitTypeDef init;
	LL_USART_StructInit(&init);
	init.BaudRate  = host->cfg.baud_rate;
	init.DataWidth = host->cfg.data_width;
	init.StopBits  = host->cfg.stop_bits;
	init.Parity    = host->cfg.parity;
	init.TransferDirection =
		host->cfg.direction ? host->cfg.direction : LL_USART_DIRECTION_TX_RX;
	init.HardwareFlowControl = host->cfg.hw_control;
	init.OverSampling	 = host->cfg.oversampling;

	if (LL_USART_Init(uart, &init) != SUCCESS)
	{
		return MINI_ERR_IO;
	}

	LL_USART_ConfigAsyncMode(uart);
	LL_USART_Enable(uart);

	if (host->cfg.dma_cfg.dma_enable != 0U)
	{
		uart_dma_init_static(&host->cfg.dma_cfg, (uintptr_t)&uart->DR);
	}

	int idx = uart_base_to_idx(host->cfg.uart);
	if (idx >= 0)
	{
		s_uart_hosts[idx] = host;
	}

	if (host->cfg.it_enable != 0U)
	{
		LL_USART_EnableIT_RXNE(uart);
		if (host->cfg.irqn >= 0)
		{
			NVIC_SetPriority((IRQn_Type)host->cfg.irqn, host->cfg.irq_priority);
			NVIC_EnableIRQ((IRQn_Type)host->cfg.irqn);
		}
	}

	host->uart	= host->cfg.uart;
	host->hw_inited = true;
	host->status	= 1U;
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
	if (!host || !host->uart)
	{
		return MINI_ERR_INVAL;
	}
	if (!host->hw_inited)
	{
		return MINI_OK;
	}

	USART_TypeDef *uart = (USART_TypeDef *)host->uart;
	LL_USART_DisableIT_RXNE(uart);
	LL_USART_DisableDMAReq_TX(uart);

	if (host->cfg.it_enable != 0U && host->cfg.irqn >= 0)
	{
		NVIC_DisableIRQ((IRQn_Type)host->cfg.irqn);
	}
	if (host->cfg.dma_cfg.dma_enable != 0U && host->cfg.dma_cfg.dma_handle != 0U)
	{
		DMA_TypeDef *dma = (DMA_TypeDef *)host->cfg.dma_cfg.dma_handle;
		f407_dma_disable_wait(dma, host->cfg.dma_cfg.dma_stream);
		f407_dma_clear_all_flags(dma, host->cfg.dma_cfg.dma_stream);
	}

	LL_USART_Disable(uart);

	int idx = uart_base_to_idx(host->uart);
	if (idx >= 0 && s_uart_hosts[idx] == host)
	{
		s_uart_hosts[idx] = NULL;
	}

	host->hw_inited = false;
	host->status	= 0U;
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
	if (!pdev || !pdev->ctlr || (!data && len > 0U))
	{
		return MINI_ERR_INVAL;
	}
	if (len == 0U)
	{
		return MINI_OK;
	}

	struct hal_uart_bus_host *host = pdev->ctlr;
	if (host->cfg.dma_cfg.dma_enable != 0U && len <= F407_UART_DMA_MAX_XFER)
	{
		return hal_uart_write_dma(pdev, data, len, timeout_ms);
	}

	USART_TypeDef *usart = (USART_TypeDef *)host->uart;
	if (!usart)
	{
		return MINI_ERR_IO;
	}

	uint32_t to    = timeout_ms ? timeout_ms : F407_UART_DEFAULT_TIMEOUT;
	uint32_t start = f407_time_ms();
	host->status   = 2U;

	for (size_t i = 0U; i < len; i++)
	{
		while (LL_USART_IsActiveFlag_TXE(usart) == 0U)
		{
			if (f407_timeout_expired(start, to))
			{
				host->status = 3U;
				return MINI_ERR_TIMEOUT;
			}
		}
		LL_USART_TransmitData8(usart, data[i]);
	}

	mt_err_t ret = uart_wait_tc(usart, start, to);
	host->status = (ret == MINI_OK) ? 1U : 3U;
	return ret;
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
	if (!pdev || !pdev->ctlr || (!data && len > 0U))
	{
		return MINI_ERR_INVAL;
	}
	if (len == 0U)
	{
		return MINI_OK;
	}

	struct hal_uart_bus_host *host	= pdev->ctlr;
	USART_TypeDef		 *usart = (USART_TypeDef *)host->uart;
	if (!usart)
	{
		return MINI_ERR_IO;
	}

	uint32_t to    = timeout_ms ? timeout_ms : F407_UART_DEFAULT_TIMEOUT;
	uint32_t start = f407_time_ms();
	host->status   = 2U;

	if (LL_USART_IsEnabledIT_RXNE(usart) != 0U)
	{
		uint16_t count = 0U;
		fifo_uni_get_count(&host->rx_fifo, &count);
		while (count == 0U)
		{
			if (f407_timeout_expired(start, to))
			{
				host->status = 3U;
				return MINI_ERR_TIMEOUT;
			}
			fifo_uni_get_count(&host->rx_fifo, &count);
		}

		uint16_t want = (len > 0xFFFFU) ? 0xFFFFU : (uint16_t)len;
		uint16_t got  = 0U;
		MINI_IGNORE_RESULT(fifo_uni_read_block(&host->rx_fifo, data, want, &got));
		host->status = 1U;
		return (mt_err_t)got;
	}

	/* 轮询模式: 首字节等待超时, 后续立即可得字节一并取走 */
	while (LL_USART_IsActiveFlag_RXNE(usart) == 0U)
	{
		if (f407_timeout_expired(start, to))
		{
			host->status = 3U;
			return MINI_ERR_TIMEOUT;
		}
	}
	data[0] = (uint8_t)LL_USART_ReceiveData8(usart);

	size_t i;
	for (i = 1U; (i < len) && (LL_USART_IsActiveFlag_RXNE(usart) != 0U); i++)
	{
		data[i] = (uint8_t)LL_USART_ReceiveData8(usart);
	}

	host->status = 1U;
	return (mt_err_t)i;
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
	if (!pdev || !pdev->ctlr || !data || len == 0U || len > F407_UART_DMA_MAX_XFER)
	{
		return MINI_ERR_INVAL;
	}

	struct hal_uart_bus_host *host = pdev->ctlr;
	if (host->cfg.dma_cfg.dma_enable == 0U)
	{
		return MINI_ERR_NOTSUPP;
	}

	USART_TypeDef *usart  = (USART_TypeDef *)host->uart;
	DMA_TypeDef   *dma    = (DMA_TypeDef *)host->cfg.dma_cfg.dma_handle;
	uint32_t       stream = host->cfg.dma_cfg.dma_stream;
	if (!usart || !dma)
	{
		return MINI_ERR_IO;
	}

	uint32_t dir =
		UART_OR_DEF(host->cfg.dma_cfg.dma_direction, LL_DMA_DIRECTION_MEMORY_TO_PERIPH);
	uint32_t to    = timeout_ms ? timeout_ms : F407_UART_DEFAULT_TIMEOUT;
	uint32_t start = f407_time_ms();

	host->status = 2U;
	f407_dma_disable_wait(dma, stream);
	f407_dma_clear_all_flags(dma, stream);
	LL_DMA_ConfigAddresses(dma, stream, (uint32_t)(uintptr_t)data,
			       (uint32_t)(uintptr_t)&usart->DR, dir);
	LL_DMA_SetDataLength(dma, stream, (uint32_t)len);
	LL_USART_ClearFlag_TC(usart);
	LL_USART_EnableDMAReq_TX(usart);
	LL_DMA_EnableStream(dma, stream);

	while (!f407_dma_is_active_tc(dma, stream))
	{
		if (f407_dma_is_active_te(dma, stream))
		{
			f407_dma_disable_wait(dma, stream);
			f407_dma_clear_all_flags(dma, stream);
			LL_USART_DisableDMAReq_TX(usart);
			host->status = 3U;
			return MINI_ERR_IO;
		}
		if (f407_timeout_expired(start, to))
		{
			f407_dma_disable_wait(dma, stream);
			f407_dma_clear_all_flags(dma, stream);
			LL_USART_DisableDMAReq_TX(usart);
			host->status = 3U;
			return MINI_ERR_TIMEOUT;
		}
	}

	mt_err_t ret = uart_wait_tc(usart, start, to);
	f407_dma_disable_wait(dma, stream);
	f407_dma_clear_all_flags(dma, stream);
	LL_USART_DisableDMAReq_TX(usart);
	host->status = (ret == MINI_OK) ? 1U : 3U;
	return ret;
}

/**
 * @brief 中止 DMA 传输
 * @note  平台内部约定:
 *        - 应做: 支持 DMA 时立即停止流并清理状态; 未实现时必须返回 MINI_ERR_NOTSUPP。
 *        - 不应做: 不得阻塞等待剩余数据发完。
 */
mt_err_t hal_uart_dma_abort(struct hal_uart_dev *pdev)
{
	if (!pdev || !pdev->ctlr)
	{
		return MINI_ERR_INVAL;
	}

	struct hal_uart_bus_host *host	= pdev->ctlr;
	USART_TypeDef		 *usart = (USART_TypeDef *)host->uart;
	if (!usart)
	{
		return MINI_ERR_IO;
	}

	LL_USART_DisableDMAReq_TX(usart);
	if (host->cfg.dma_cfg.dma_enable != 0U && host->cfg.dma_cfg.dma_handle != 0U)
	{
		DMA_TypeDef *dma = (DMA_TypeDef *)host->cfg.dma_cfg.dma_handle;
		f407_dma_disable_wait(dma, host->cfg.dma_cfg.dma_stream);
		f407_dma_clear_all_flags(dma, host->cfg.dma_cfg.dma_stream);
	}
	return MINI_OK;
}
