/**
 * @file hal_i2c.c
 * @brief CH32V307 I2C HAL (基于 WCH SPL ch32v30x_i2c / ch32v30x_dma / ch32v30x_gpio)
 * @note  CH32V307 移植要点:
 *        - I2C1/I2C2 挂载 APB1, 仅支持 7-bit 地址 (addr_width!=0 返回 NOTSUPP), 传输内部左移 1 位
 *        - sync 同时传 tx+rx 走 Repeated START; DMA 通道与时钟统一走 ch32_hal_dma.h
 *
 * +------------------------------------------------------------------------------------------------------------+
 * | VFS (vfs-i2c.c) DTS -> HAL 字段映射                                                                        |
 * +-----------+--------------------------------------------------+---------------------------------------------+
 * | 级别      | DTS 属性                                         | HAL 配置字段                                |
 * +-----------+--------------------------------------------------+---------------------------------------------+
 * | Host 必选 | i2c-base / i2c-clk                               | cfg.i2c / cfg.i2c_clk_periph                |
 * | Host 必选 | scl-{port,pin,clk,af} / sda-{port,pin,clk,af}    | cfg.scl.* / cfg.sda.*                       |
 * | Host 可选 | scl/sda-{output-type,speed,mode,pull}            | cfg.{scl,sda}.*                             |
 * | Host 可选 | irqn / irq-priority / it-enable / i2c-mode       | cfg.{irqn,irq_priority,it_enable,mode}      |
 * | Host 可选 | max-transfer-buffer / dma-{tx,rx}-cfg[14]        | cfg.{max_transfer_sz,dma_tx,dma_rx}         |
 * | Client    | reg / i2c-address / clock-frequency / ack-enable | dev_cfg.{address,clock_speed_hz,ack_enable} |
 * +-----------+--------------------------------------------------+---------------------------------------------+
 */

#include "hal_i2c.h"

#include "ch32_hal_dma.h"
#include "ch32v30x_gpio.h"
#include "ch32v30x_i2c.h"
#include "ch32v30x_rcc.h"
#include "core_riscv.h"
#include "mini_time.h"
#include "status.h"
#include <string.h>

/* 使能引脚时钟并配置 I2C 引脚复用开漏与重映射 */
static void i2c_pin_apply(const struct hal_i2c_pin_cfg *pin)
{
	GPIO_InitTypeDef init;

	if ((pin->port == 0U) || (pin->pin == 0U))
		return;

	if (pin->clk_bus != 0U)
		RCC_APB2PeriphClockCmd(pin->clk_bus, ENABLE);

	GPIO_StructInit(&init);
	init.GPIO_Pin	= pin->pin;
	init.GPIO_Mode	= (pin->mode != 0U) ? (GPIOMode_TypeDef)pin->mode : GPIO_Mode_AF_OD;
	init.GPIO_Speed = (pin->speed != 0U) ? (GPIOSpeed_TypeDef)pin->speed : GPIO_Speed_50MHz;
	GPIO_Init((GPIO_TypeDef *)pin->port, &init);

	if (pin->af != 0U)
	{
		RCC_APB2PeriphClockCmd(RCC_APB2Periph_AFIO, ENABLE);
		GPIO_PinRemapConfig(pin->af, ENABLE);
	}
}

/* 判定总线等待是否超时 (timeout_ms==0 表示不等待) */
static bool i2c_timeout(uint32_t start_ms, uint32_t timeout_ms)
{
	if (timeout_ms == 0U)
		return true;
	return (uint32_t)(mini_time_ms() - start_ms) >= timeout_ms;
}

/* 有界等待指定 I2C 事件, 遇 NACK 或超时自动发 STOP */
static mt_err_t i2c_wait_event(I2C_TypeDef *i2c, uint32_t event, uint32_t start_ms,
			       uint32_t timeout_ms)
{
	while (I2C_CheckEvent(i2c, event) == NoREADY)
	{
		if (I2C_GetFlagStatus(i2c, I2C_FLAG_AF) != RESET)
		{
			I2C_ClearFlag(i2c, I2C_FLAG_AF);
			I2C_GenerateSTOP(i2c, ENABLE);
			return MINI_ERR_IO;
		}
		if (i2c_timeout(start_ms, timeout_ms))
		{
			I2C_GenerateSTOP(i2c, ENABLE);
			return MINI_ERR_TIMEOUT;
		}
	}
	return MINI_OK;
}

/* 按需切换 I2C 速率/模式/从机地址配置 (一致时跳过) */
static void i2c_apply_device_cfg(struct hal_i2c_bus_host *host,
				 const struct hal_i2c_device_config *dev_cfg)
{
	I2C_TypeDef    *i2c = (I2C_TypeDef *)host->i2c;
	I2C_InitTypeDef init;
	uint16_t	own_addr;

	if (host->hw_inited && (memcmp(&host->active_cfg, dev_cfg, sizeof(*dev_cfg)) == 0))
		return;

	I2C_Cmd(i2c, DISABLE);
	I2C_StructInit(&init);
	init.I2C_ClockSpeed = (dev_cfg->clock_speed_hz != 0U) ? dev_cfg->clock_speed_hz : 100000U;
	init.I2C_Mode	    = (uint16_t)host->cfg.mode;
	init.I2C_DutyCycle =
		(dev_cfg->duty_cycle != 0U) ? (uint16_t)dev_cfg->duty_cycle : I2C_DutyCycle_2;
	own_addr = (uint16_t)((dev_cfg->own_address != 0U) ? dev_cfg->own_address : dev_cfg->address);
	init.I2C_OwnAddress1	     = (uint16_t)(own_addr << 1);
	init.I2C_Ack		     = (dev_cfg->ack_enable != 0U) ? I2C_Ack_Enable : I2C_Ack_Enable;
	init.I2C_AcknowledgedAddress = I2C_AcknowledgedAddress_7bit;
	I2C_Init(i2c, &init);

	if (dev_cfg->pec_enable != 0U)
		I2C_CalculatePEC(i2c, ENABLE);

	I2C_Cmd(i2c, ENABLE);
	host->active_cfg = *dev_cfg;
	host->hw_inited	 = true;
}

/* 主机轮询写事务核心 (可选末尾是否发 STOP 以支持 Repeated START) */
static mt_err_t i2c_master_write_core(I2C_TypeDef *i2c, uint8_t addr7, const uint8_t *tx,
				      size_t len, bool send_stop, uint32_t start_ms,
				      uint32_t timeout_ms)
{
	mt_err_t ret;

	I2C_GenerateSTART(i2c, ENABLE);
	ret = i2c_wait_event(i2c, I2C_EVENT_MASTER_MODE_SELECT, start_ms, timeout_ms);
	if (ret != MINI_OK)
		return ret;

	I2C_Send7bitAddress(i2c, (uint8_t)(addr7 << 1), I2C_Direction_Transmitter);
	ret = i2c_wait_event(i2c, I2C_EVENT_MASTER_TRANSMITTER_MODE_SELECTED, start_ms, timeout_ms);
	if (ret != MINI_OK)
		return ret;

	for (size_t i = 0U; i < len; i++)
	{
		I2C_SendData(i2c, tx[i]);
		ret = i2c_wait_event(i2c, I2C_EVENT_MASTER_BYTE_TRANSMITTED, start_ms, timeout_ms);
		if (ret != MINI_OK)
			return ret;
	}

	if (send_stop)
		I2C_GenerateSTOP(i2c, ENABLE);

	return MINI_OK;
}

/* 主机轮询读事务核心 (末字节前关 ACK 并发 STOP) */
static mt_err_t i2c_master_read_core(I2C_TypeDef *i2c, uint8_t addr7, uint8_t *rx, size_t len,
				     uint32_t start_ms, uint32_t timeout_ms)
{
	mt_err_t ret;

	I2C_AcknowledgeConfig(i2c, ENABLE);
	I2C_GenerateSTART(i2c, ENABLE);
	ret = i2c_wait_event(i2c, I2C_EVENT_MASTER_MODE_SELECT, start_ms, timeout_ms);
	if (ret != MINI_OK)
		return ret;

	I2C_Send7bitAddress(i2c, (uint8_t)(addr7 << 1), I2C_Direction_Receiver);
	ret = i2c_wait_event(i2c, I2C_EVENT_MASTER_RECEIVER_MODE_SELECTED, start_ms, timeout_ms);
	if (ret != MINI_OK)
		return ret;

	for (size_t i = 0U; i < len; i++)
	{
		/* F1 型 I2C 须在读走最后一字节前关 ACK 并置 STOP, 否则会多发一个字节时钟 */
		if (i == (len - 1U))
		{
			I2C_AcknowledgeConfig(i2c, DISABLE);
			I2C_GenerateSTOP(i2c, ENABLE);
		}
		ret = i2c_wait_event(i2c, I2C_EVENT_MASTER_BYTE_RECEIVED, start_ms, timeout_ms);
		if (ret != MINI_OK)
		{
			I2C_AcknowledgeConfig(i2c, ENABLE);
			return ret;
		}
		rx[i] = I2C_ReceiveData(i2c);
	}

	I2C_AcknowledgeConfig(i2c, ENABLE);
	return MINI_OK;
}

/**
 * @brief 初始化 I2C 总线主机对象 (i2c_bus_host_init 调用, 仅绑定与缓存)
 * @note  平台内部约定:
 *        - 应做: host==NULL 或 cfg==NULL 返回 MINI_ERR_INVAL; 缓存 host->i2c 与引脚/总线配置, 支持重复调用恢复。
 *        - 不应做: 不得在此使能外设 PE 位或发起总线信号 (硬件打开在 dev_hw_open 完成)。
 */
mt_err_t hal_i2c_bus_host_init(struct hal_i2c_bus_host *host, int hw_idx,
			       const struct hal_i2c_bus_config *cfg)
{
	if ((host == NULL) || (cfg == NULL) || (cfg->i2c == 0U))
		return MINI_ERR_INVAL;

	if (host->hw_inited || (host->ref_count > 0))
		(void)hal_i2c_bus_host_deinit(host);

	host->cfg	= *cfg;
	host->i2c	= cfg->i2c;
	host->hw_idx	= hw_idx;
	host->ref_count = 0;
	host->bus_ready = false;
	host->hw_inited = false;
	(void)memset(&host->active_cfg, 0, sizeof(host->active_cfg));
	return MINI_OK;
}

/**
 * @brief 反初始化 I2C 总线主机对象
 * @note  平台内部约定:
 *        - 应做: host==NULL 返回 MINI_ERR_INVAL; 关闭外设使能位 (如清 PE) 与控制器时钟。
 *        - 不应做: 不得在总线仍有未释放状态时跳过关闭操作。
 */
mt_err_t hal_i2c_bus_host_deinit(struct hal_i2c_bus_host *host)
{
	if (host == NULL)
		return MINI_ERR_INVAL;

	if (host->hw_inited && (host->cfg.irqn >= 0))
		NVIC_DisableIRQ((IRQn_Type)host->cfg.irqn);

	if (host->hw_inited && (host->i2c != 0U))
	{
		I2C_Cmd((I2C_TypeDef *)host->i2c, DISABLE);
		I2C_DeInit((I2C_TypeDef *)host->i2c);
	}
	host->bus_ready = false;
	host->hw_inited = false;
	host->ref_count = 0;
	return MINI_OK;
}

/**
 * @brief 初始化并绑定 I2C 从设备对象到总线主机
 * @note  平台内部约定:
 *        - 应做: pdev==NULL、host==NULL 或 dev_cfg==NULL 返回 MINI_ERR_INVAL; 绑定 pdev->ctlr=host 与从机地址配置。
 *        - 不应做: 不得在此发起任何 I2C 总线起始信号。
 */
mt_err_t hal_i2c_dev_init(struct hal_i2c_dev *pdev, struct hal_i2c_bus_host *host,
			  const struct hal_i2c_device_config *dev_cfg)
{
	if ((pdev == NULL) || (host == NULL) || (dev_cfg == NULL))
		return MINI_ERR_INVAL;
	if (dev_cfg->addr_width != 0U)
		return MINI_ERR_NOTSUPP;

	while ((pdev->hw_open > 0) && (pdev->ctlr != NULL))
		(void)hal_i2c_dev_hw_close(pdev);

	pdev->ctlr    = host;
	pdev->cfg     = *dev_cfg;
	pdev->hw_open = 0;
	return MINI_OK;
}

/**
 * @brief 反初始化 I2C 从设备对象
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 清理设备绑定状态。
 *        - 不应做: 不得影响同总线上其它已注册从设备。
 */
mt_err_t hal_i2c_dev_deinit(struct hal_i2c_dev *pdev)
{
	if (pdev == NULL)
		return MINI_ERR_INVAL;

	while ((pdev->hw_open > 0) && (pdev->ctlr != NULL))
		(void)hal_i2c_dev_hw_close(pdev);

	pdev->ctlr    = NULL;
	pdev->hw_open = 0;
	return MINI_OK;
}

/**
 * @brief 打开 I2C 设备硬件
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 配置 SCL/SDA 开漏复用与上拉、设置通信速率并使能外设 (如 PE=1)。
 *        - 不应做: 不得将 SCL/SDA 配置为推挽输出 (I2C 必须开漏以防总线冲突)。
 */
mt_err_t hal_i2c_dev_hw_open(struct hal_i2c_dev *pdev)
{
	struct hal_i2c_bus_host *host;

	if ((pdev == NULL) || (pdev->ctlr == NULL))
		return MINI_ERR_INVAL;

	host = pdev->ctlr;
	if (host->ref_count == 0)
	{
		if (host->cfg.i2c_clk_periph != 0U)
			RCC_APB1PeriphClockCmd(host->cfg.i2c_clk_periph, ENABLE);

		i2c_pin_apply(&host->cfg.scl);
		i2c_pin_apply(&host->cfg.sda);
		if (host->cfg.smbus_alert_enable != 0U)
			i2c_pin_apply(&host->cfg.smbus_alert);

		if ((host->cfg.it_enable != 0U) && (host->cfg.irqn >= 0))
		{
			NVIC_SetPriority((IRQn_Type)host->cfg.irqn,
					 (uint8_t)host->cfg.irq_priority);
			NVIC_EnableIRQ((IRQn_Type)host->cfg.irqn);
		}
		host->bus_ready = true;
	}

	host->ref_count++;
	pdev->hw_open++;
	return MINI_OK;
}

/**
 * @brief 关闭 I2C 设备硬件
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 停止进行中的传输并维护设备关闭状态。
 *        - 不应做: 若同一总线上仍有其它从设备客户端在线, 不得直接断电整个控制器。
 */
mt_err_t hal_i2c_dev_hw_close(struct hal_i2c_dev *pdev)
{
	struct hal_i2c_bus_host *host;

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
		if (host->cfg.irqn >= 0)
			NVIC_DisableIRQ((IRQn_Type)host->cfg.irqn);
		I2C_Cmd((I2C_TypeDef *)host->i2c, DISABLE);
		host->hw_inited = false;
		host->bus_ready = false;
	}
	return MINI_OK;
}

/**
 * @brief I2C 主机同步写
 * @note  平台内部约定:
 *        - 应做: pdev==NULL、tx==NULL 或 len==0 返回 MINI_ERR_INVAL; 从机无应答返回 MINI_ERR_IO, 超时返回 MINI_ERR_TIMEOUT, 出错后释放总线。
 *        - 不应做: 不得在 NACK 后继续死等 TXE 忽略超时。
 */
mt_err_t hal_i2c_write(struct hal_i2c_dev *pdev, const uint8_t *tx, size_t len, uint32_t timeout_ms)
{
	I2C_TypeDef *i2c;
	uint32_t     start;

	if ((pdev == NULL) || (pdev->ctlr == NULL) || ((len > 0U) && (tx == NULL)))
		return MINI_ERR_INVAL;
	if (len == 0U)
		return MINI_OK;

	i2c_apply_device_cfg(pdev->ctlr, &pdev->cfg);
	i2c   = (I2C_TypeDef *)pdev->ctlr->i2c;
	start = mini_time_ms();

	while (I2C_GetFlagStatus(i2c, I2C_FLAG_BUSY) != RESET)
	{
		if (i2c_timeout(start, timeout_ms))
			return MINI_ERR_TIMEOUT;
	}

	return i2c_master_write_core(i2c, (uint8_t)pdev->cfg.address, tx, len, true, start,
				     timeout_ms);
}

/**
 * @brief I2C 主机同步读
 * @note  平台内部约定:
 *        - 应做: pdev==NULL、rx==NULL 或 len==0 返回 MINI_ERR_INVAL; 从机无应答返回 MINI_ERR_IO, 超时返回 MINI_ERR_TIMEOUT, 末字节发送 NACK + STOP。
 *        - 不应做: 不得在出错后遗留总线忙状态。
 */
mt_err_t hal_i2c_read(struct hal_i2c_dev *pdev, uint8_t *rx, size_t len, uint32_t timeout_ms)
{
	I2C_TypeDef *i2c;
	uint32_t     start;

	if ((pdev == NULL) || (pdev->ctlr == NULL) || ((len > 0U) && (rx == NULL)))
		return MINI_ERR_INVAL;
	if (len == 0U)
		return MINI_OK;

	i2c_apply_device_cfg(pdev->ctlr, &pdev->cfg);
	i2c   = (I2C_TypeDef *)pdev->ctlr->i2c;
	start = mini_time_ms();

	while (I2C_GetFlagStatus(i2c, I2C_FLAG_BUSY) != RESET)
	{
		if (i2c_timeout(start, timeout_ms))
			return MINI_ERR_TIMEOUT;
	}

	return i2c_master_read_core(i2c, (uint8_t)pdev->cfg.address, rx, len, start, timeout_ms);
}

/**
 * @brief I2C 同步先写后读 (Repeated Start)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL、tx==NULL、rx==NULL 或 len==0 返回 MINI_ERR_INVAL; 从机 NACK 时返回 MINI_ERR_IO, 超时返回 MINI_ERR_TIMEOUT 并发送 STOP 释放总线。
 *        - 不应做: 不得在出错或 NACK 时遗漏 STOP/错误标志清理导致总线死锁。
 */
mt_err_t hal_i2c_sync(struct hal_i2c_dev *pdev, const uint8_t *tx, uint8_t *rx, size_t len,
		      uint32_t timeout_ms)
{
	I2C_TypeDef *i2c;
	uint32_t     start;
	mt_err_t     ret;

	if ((pdev == NULL) || (pdev->ctlr == NULL))
		return MINI_ERR_INVAL;
	if (len == 0U)
		return MINI_OK;
	if ((tx == NULL) && (rx == NULL))
		return MINI_ERR_INVAL;

	if (rx == NULL)
		return hal_i2c_write(pdev, tx, len, timeout_ms);
	if (tx == NULL)
		return hal_i2c_read(pdev, rx, len, timeout_ms);

	i2c_apply_device_cfg(pdev->ctlr, &pdev->cfg);
	i2c   = (I2C_TypeDef *)pdev->ctlr->i2c;
	start = mini_time_ms();

	while (I2C_GetFlagStatus(i2c, I2C_FLAG_BUSY) != RESET)
	{
		if (i2c_timeout(start, timeout_ms))
			return MINI_ERR_TIMEOUT;
	}

	ret = i2c_master_write_core(i2c, (uint8_t)pdev->cfg.address, tx, len, false, start,
				    timeout_ms);
	if (ret != MINI_OK)
		return ret;

	return i2c_master_read_core(i2c, (uint8_t)pdev->cfg.address, rx, len, start, timeout_ms);
}

/**
 * @brief I2C DMA 写 (i2c_bus AUTO 模式会先尝试本接口)
 * @note  平台内部约定:
 *        - 应做: 支持 DMA 时完成发送; 未实现时必须返回 MINI_ERR_NOTSUPP (上层据此回退到 hal_i2c_write)。
 *        - 不应做: 未实现时不得返回 MINI_ERR_IO 或 MINI_ERR_INVAL (会阻断上层回退)。
 */
mt_err_t hal_i2c_dma_write(struct hal_i2c_dev *pdev, const uint8_t *tx, size_t len,
			   uint32_t timeout_ms)
{
	const struct hal_i2c_dma_config *dma_cfg;
	I2C_TypeDef			*i2c;
	DMA_Channel_TypeDef		*chan;
	DMA_InitTypeDef			 dma_init;
	uint32_t			 start;
	mt_err_t			 ret;

	if ((pdev == NULL) || (pdev->ctlr == NULL) || ((len > 0U) && (tx == NULL)))
		return MINI_ERR_INVAL;
	if (len == 0U)
		return MINI_OK;

	dma_cfg = &pdev->ctlr->cfg.dma_tx;
	if ((dma_cfg->dma_enable == 0U) || (dma_cfg->dma_handle == 0U))
		return MINI_ERR_NOTSUPP;

	chan = ch32_dma_channel(dma_cfg->dma_handle, dma_cfg->dma_stream);
	if ((chan == NULL) || (len > 0xFFFFU))
		return MINI_ERR_INVAL;

	i2c_apply_device_cfg(pdev->ctlr, &pdev->cfg);
	i2c   = (I2C_TypeDef *)pdev->ctlr->i2c;
	start = mini_time_ms();

	ch32_dma_clk_enable(dma_cfg->dma_handle);
	DMA_DeInit(chan);
	DMA_StructInit(&dma_init);
	dma_init.DMA_PeripheralBaseAddr = (uint32_t)(uintptr_t)&i2c->DATAR;
	dma_init.DMA_MemoryBaseAddr	= (uint32_t)(uintptr_t)tx;
	dma_init.DMA_DIR		= DMA_DIR_PeripheralDST;
	dma_init.DMA_BufferSize		= (uint32_t)len;
	dma_init.DMA_PeripheralInc	= DMA_PeripheralInc_Disable;
	dma_init.DMA_MemoryInc		= DMA_MemoryInc_Enable;
	dma_init.DMA_PeripheralDataSize = DMA_PeripheralDataSize_Byte;
	dma_init.DMA_MemoryDataSize	= DMA_MemoryDataSize_Byte;
	dma_init.DMA_Mode		= DMA_Mode_Normal;
	dma_init.DMA_Priority		= dma_cfg->dma_priority;
	dma_init.DMA_M2M		= DMA_M2M_Disable;
	DMA_Init(chan, &dma_init);

	while (I2C_GetFlagStatus(i2c, I2C_FLAG_BUSY) != RESET)
	{
		if (i2c_timeout(start, timeout_ms))
			return MINI_ERR_TIMEOUT;
	}

	I2C_GenerateSTART(i2c, ENABLE);
	ret = i2c_wait_event(i2c, I2C_EVENT_MASTER_MODE_SELECT, start, timeout_ms);
	if (ret != MINI_OK)
		return ret;

	I2C_Send7bitAddress(i2c, (uint8_t)(pdev->cfg.address << 1), I2C_Direction_Transmitter);
	ret = i2c_wait_event(i2c, I2C_EVENT_MASTER_TRANSMITTER_MODE_SELECTED, start, timeout_ms);
	if (ret != MINI_OK)
		return ret;

	I2C_DMACmd(i2c, ENABLE);
	DMA_Cmd(chan, ENABLE);

	while (DMA_GetCurrDataCounter(chan) != 0U)
	{
		if (i2c_timeout(start, timeout_ms))
		{
			DMA_Cmd(chan, DISABLE);
			I2C_DMACmd(i2c, DISABLE);
			I2C_GenerateSTOP(i2c, ENABLE);
			return MINI_ERR_TIMEOUT;
		}
	}

	ret = i2c_wait_event(i2c, I2C_EVENT_MASTER_BYTE_TRANSMITTED, start, timeout_ms);
	DMA_Cmd(chan, DISABLE);
	I2C_DMACmd(i2c, DISABLE);
	I2C_GenerateSTOP(i2c, ENABLE);
	return ret;
}

/**
 * @brief I2C DMA 读 (i2c_bus AUTO 模式会先尝试本接口)
 * @note  平台内部约定:
 *        - 应做: 支持 DMA 时完成接收; 未实现时必须返回 MINI_ERR_NOTSUPP (上层据此回退到 hal_i2c_read)。
 *        - 不应做: 未实现时不得返回 MINI_ERR_IO 或 MINI_ERR_INVAL (会阻断上层回退)。
 */
mt_err_t hal_i2c_dma_read(struct hal_i2c_dev *pdev, uint8_t *rx, size_t len, uint32_t timeout_ms)
{
	const struct hal_i2c_dma_config *dma_cfg;
	I2C_TypeDef			*i2c;
	DMA_Channel_TypeDef		*chan;
	DMA_InitTypeDef			 dma_init;
	uint32_t			 start;
	mt_err_t			 ret;

	if ((pdev == NULL) || (pdev->ctlr == NULL) || ((len > 0U) && (rx == NULL)))
		return MINI_ERR_INVAL;
	if (len == 0U)
		return MINI_OK;

	dma_cfg = &pdev->ctlr->cfg.dma_rx;
	if ((dma_cfg->dma_enable == 0U) || (dma_cfg->dma_handle == 0U))
		return MINI_ERR_NOTSUPP;
	/* F1 型 I2C DMA 不支持单字节接收自动发 NACK, len==1 回退同步轮询 */
	if (len == 1U)
		return hal_i2c_read(pdev, rx, len, timeout_ms);

	chan = ch32_dma_channel(dma_cfg->dma_handle, dma_cfg->dma_stream);
	if ((chan == NULL) || (len > 0xFFFFU))
		return MINI_ERR_INVAL;

	i2c_apply_device_cfg(pdev->ctlr, &pdev->cfg);
	i2c   = (I2C_TypeDef *)pdev->ctlr->i2c;
	start = mini_time_ms();

	ch32_dma_clk_enable(dma_cfg->dma_handle);
	DMA_DeInit(chan);
	DMA_StructInit(&dma_init);
	dma_init.DMA_PeripheralBaseAddr = (uint32_t)(uintptr_t)&i2c->DATAR;
	dma_init.DMA_MemoryBaseAddr	= (uint32_t)(uintptr_t)rx;
	dma_init.DMA_DIR		= DMA_DIR_PeripheralSRC;
	dma_init.DMA_BufferSize		= (uint32_t)len;
	dma_init.DMA_PeripheralInc	= DMA_PeripheralInc_Disable;
	dma_init.DMA_MemoryInc		= DMA_MemoryInc_Enable;
	dma_init.DMA_PeripheralDataSize = DMA_PeripheralDataSize_Byte;
	dma_init.DMA_MemoryDataSize	= DMA_MemoryDataSize_Byte;
	dma_init.DMA_Mode		= DMA_Mode_Normal;
	dma_init.DMA_Priority		= dma_cfg->dma_priority;
	dma_init.DMA_M2M		= DMA_M2M_Disable;
	DMA_Init(chan, &dma_init);

	while (I2C_GetFlagStatus(i2c, I2C_FLAG_BUSY) != RESET)
	{
		if (i2c_timeout(start, timeout_ms))
			return MINI_ERR_TIMEOUT;
	}

	/* 置位 LAST 使 DMA 在最后一个字节自动发 NACK */
	I2C_AcknowledgeConfig(i2c, ENABLE);
	I2C_DMALastTransferCmd(i2c, ENABLE);
	I2C_GenerateSTART(i2c, ENABLE);
	ret = i2c_wait_event(i2c, I2C_EVENT_MASTER_MODE_SELECT, start, timeout_ms);
	if (ret != MINI_OK)
		return ret;

	I2C_Send7bitAddress(i2c, (uint8_t)(pdev->cfg.address << 1), I2C_Direction_Receiver);
	ret = i2c_wait_event(i2c, I2C_EVENT_MASTER_RECEIVER_MODE_SELECTED, start, timeout_ms);
	if (ret != MINI_OK)
		return ret;

	I2C_DMACmd(i2c, ENABLE);
	DMA_Cmd(chan, ENABLE);

	while (DMA_GetCurrDataCounter(chan) != 0U)
	{
		if (i2c_timeout(start, timeout_ms))
		{
			DMA_Cmd(chan, DISABLE);
			I2C_DMACmd(i2c, DISABLE);
			I2C_DMALastTransferCmd(i2c, DISABLE);
			I2C_GenerateSTOP(i2c, ENABLE);
			return MINI_ERR_TIMEOUT;
		}
	}

	DMA_Cmd(chan, DISABLE);
	I2C_DMACmd(i2c, DISABLE);
	I2C_DMALastTransferCmd(i2c, DISABLE);
	I2C_GenerateSTOP(i2c, ENABLE);
	return MINI_OK;
}

/**
 * @brief I2C DMA 先写后读 (i2c_bus AUTO 模式会先尝试本接口)
 * @note  平台内部约定:
 *        - 应做: 支持 DMA 复合传输时完成写读; 未实现时必须返回 MINI_ERR_NOTSUPP (上层据此回退到 hal_i2c_sync)。
 *        - 不应做: 未实现时不得返回 MINI_ERR_IO 或 MINI_ERR_INVAL (会阻断上层回退)。
 */
mt_err_t hal_i2c_dma_write_then_read(struct hal_i2c_dev *pdev, const uint8_t *tx, uint8_t *rx,
				     size_t len, uint32_t timeout_ms)
{
	I2C_TypeDef *i2c;
	uint32_t     start;
	mt_err_t     ret;

	if ((pdev == NULL) || (pdev->ctlr == NULL) || (tx == NULL) || (rx == NULL))
		return MINI_ERR_INVAL;
	if (len == 0U)
		return MINI_OK;
	if ((pdev->ctlr->cfg.dma_tx.dma_enable == 0U) && (pdev->ctlr->cfg.dma_rx.dma_enable == 0U))
		return MINI_ERR_NOTSUPP;

	i2c_apply_device_cfg(pdev->ctlr, &pdev->cfg);
	i2c   = (I2C_TypeDef *)pdev->ctlr->i2c;
	start = mini_time_ms();

	while (I2C_GetFlagStatus(i2c, I2C_FLAG_BUSY) != RESET)
	{
		if (i2c_timeout(start, timeout_ms))
			return MINI_ERR_TIMEOUT;
	}

	ret = i2c_master_write_core(i2c, (uint8_t)pdev->cfg.address, tx, len, false, start,
				    timeout_ms);
	if (ret != MINI_OK)
		return ret;

	return i2c_master_read_core(i2c, (uint8_t)pdev->cfg.address, rx, len, start, timeout_ms);
}

/**
 * @brief I2C 从机同步收发
 * @note  平台内部约定:
 *        - 应做: pdev==NULL、len==0 或自身地址未配置 (pdev->cfg.address==0) 必须先返回 MINI_ERR_INVAL, 不得进入总线等待。
 *        - 不应做: 不得在从机模式下主动发送 START/STOP 抢占总线。
 */
mt_err_t hal_i2c_slave_sync(struct hal_i2c_dev *pdev, const uint8_t *tx, uint8_t *rx, size_t len,
			    uint32_t timeout_ms)
{
	I2C_TypeDef *i2c;
	uint32_t     start;

	if ((pdev == NULL) || (pdev->ctlr == NULL))
		return MINI_ERR_INVAL;
	if (len == 0U)
		return MINI_OK;

	i2c_apply_device_cfg(pdev->ctlr, &pdev->cfg);
	i2c   = (I2C_TypeDef *)pdev->ctlr->i2c;
	start = mini_time_ms();

	I2C_AcknowledgeConfig(i2c, ENABLE);
	while (I2C_GetFlagStatus(i2c, I2C_FLAG_ADDR) == RESET)
	{
		if (i2c_timeout(start, timeout_ms))
			return MINI_ERR_TIMEOUT;
	}

	if (I2C_GetFlagStatus(i2c, I2C_FLAG_TRA) != RESET)
	{
		/* 主机读我们 -> 从机发送 */
		if (tx == NULL)
			return MINI_ERR_INVAL;
		for (size_t i = 0U; i < len; i++)
		{
			while (I2C_GetFlagStatus(i2c, I2C_FLAG_TXE) == RESET)
			{
				if (I2C_GetFlagStatus(i2c, I2C_FLAG_AF) != RESET)
				{
					I2C_ClearFlag(i2c, I2C_FLAG_AF);
					return MINI_OK;
				}
				if (i2c_timeout(start, timeout_ms))
					return MINI_ERR_TIMEOUT;
			}
			I2C_SendData(i2c, tx[i]);
		}
		I2C_ClearFlag(i2c, I2C_FLAG_AF);
		return MINI_OK;
	}

	/* 主机写我们 -> 从机接收 */
	if (rx == NULL)
		return MINI_ERR_INVAL;
	for (size_t i = 0U; i < len; i++)
	{
		while (I2C_GetFlagStatus(i2c, I2C_FLAG_RXNE) == RESET)
		{
			if (i2c_timeout(start, timeout_ms))
				return MINI_ERR_TIMEOUT;
		}
		rx[i] = I2C_ReceiveData(i2c);
	}
	if (I2C_GetFlagStatus(i2c, I2C_FLAG_STOPF) != RESET)
		I2C_Cmd(i2c, ENABLE); /* 读 STAR1 后写 CTLR1 清 STOPF */
	return MINI_OK;
}

/**
 * @brief I2C 从机预装载发送数据
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 或 data==NULL 返回 MINI_ERR_INVAL; 预装待发数据供主机后续读走。
 *        - 不应做: 不得在此阻塞等待主机发起读请求。
 */
mt_err_t hal_i2c_slave_queue_tx(struct hal_i2c_dev *pdev, const uint8_t *data, size_t len,
				uint32_t timeout_ms)
{
	return hal_i2c_slave_sync(pdev, data, NULL, len, timeout_ms);
}

/**
 * @brief 获取 I2C 从机传输结果
 * @note  平台内部约定:
 *        - 应做: pdev==NULL、rx_data==NULL 或 rx_cap==0 返回 MINI_ERR_INVAL; 拷贝接收数据并回传实际长度。
 *        - 不应做: 不得越界写入 rx_data (需受 rx_cap 限制)。
 */
mt_err_t hal_i2c_slave_get_trans_result(struct hal_i2c_dev *pdev, uint8_t *rx_data, size_t rx_cap,
					size_t *trans_len, uint32_t timeout_ms)
{
	I2C_TypeDef *i2c;
	uint32_t     start;
	size_t	     got = 0U;

	if ((pdev == NULL) || (pdev->ctlr == NULL) || (rx_data == NULL) || (trans_len == NULL))
		return MINI_ERR_INVAL;

	*trans_len = 0U;
	i2c_apply_device_cfg(pdev->ctlr, &pdev->cfg);
	i2c   = (I2C_TypeDef *)pdev->ctlr->i2c;
	start = mini_time_ms();

	I2C_AcknowledgeConfig(i2c, ENABLE);
	while (I2C_CheckEvent(i2c, I2C_EVENT_SLAVE_RECEIVER_ADDRESS_MATCHED) == NoREADY)
	{
		if (i2c_timeout(start, timeout_ms))
			return MINI_ERR_TIMEOUT;
	}

	while (got < rx_cap)
	{
		if (I2C_GetFlagStatus(i2c, I2C_FLAG_RXNE) != RESET)
		{
			rx_data[got++] = I2C_ReceiveData(i2c);
			continue;
		}
		if (I2C_GetFlagStatus(i2c, I2C_FLAG_STOPF) != RESET)
		{
			I2C_Cmd(i2c, ENABLE);
			break;
		}
		if (i2c_timeout(start, timeout_ms))
			return MINI_ERR_TIMEOUT;
	}

	*trans_len = got;
	return MINI_OK;
}
