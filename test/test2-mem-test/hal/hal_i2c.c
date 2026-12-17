/**
 * @file hal_i2c.c
 * @brief STM32F103C8T6 I2C HAL (纯 LL 实现: stm32f1xx_ll_i2c.h / ll_dma.h / ll_gpio.h)
 * @note  I2C1 / I2C2 挂载 APB1 (36 MHz), 仅支持 7-bit 地址 (addr_width != 0 返回 NOTSUPP)。
 *        支持主机轮询写/读/Repeated-START、DMA 写/读/写读及从机同步收发。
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

#include "f103_hal_common.h"
#include "mini_time.h"
#include "status.h"
#include "stm32f1xx_ll_i2c.h"
#include <string.h>

static void i2c_clk_enable(uintptr_t i2c_base, uint32_t clk_periph)
{
	if (clk_periph != 0U)
	{
		LL_APB1_GRP1_EnableClock(clk_periph);
		return;
	}
	if (i2c_base == I2C1_BASE)
		LL_APB1_GRP1_EnableClock(LL_APB1_GRP1_PERIPH_I2C1);
	else if (i2c_base == I2C2_BASE)
		LL_APB1_GRP1_EnableClock(LL_APB1_GRP1_PERIPH_I2C2);
}

static void i2c_pin_apply(const struct hal_i2c_pin_cfg *pin)
{
	GPIO_TypeDef *port;
	uint32_t      ll_pin;

	if ((pin->port == 0U) || (pin->pin == 0U))
		return;

	f103_gpio_enable_clk(pin->port, pin->clk_bus);
	port   = (GPIO_TypeDef *)pin->port;
	ll_pin = f103_gpio_to_ll_pin((uint32_t)pin->pin);

	/* I2C 引脚强制复用开漏输出 */
	LL_GPIO_SetPinMode(port, ll_pin, LL_GPIO_MODE_ALTERNATE);
	LL_GPIO_SetPinSpeed(port, ll_pin,
			    (pin->speed != 0U) ? pin->speed : LL_GPIO_SPEED_FREQ_HIGH);
	LL_GPIO_SetPinOutputType(port, ll_pin, LL_GPIO_OUTPUT_OPENDRAIN);

	if (pin->af != 0U)
		f103_afio_apply_remap(pin->af);
}

static bool i2c_timeout(uint32_t start_ms, uint32_t timeout_ms)
{
	if (timeout_ms == 0U)
		return true;
	return (uint32_t)(mini_time_ms() - start_ms) >= timeout_ms;
}

static mt_err_t i2c_wait_sb(I2C_TypeDef *i2c, uint32_t start_ms, uint32_t timeout_ms)
{
	while (LL_I2C_IsActiveFlag_SB(i2c) == 0U)
	{
		if (i2c_timeout(start_ms, timeout_ms))
		{
			LL_I2C_GenerateStopCondition(i2c);
			return MINI_ERR_TIMEOUT;
		}
	}
	return MINI_OK;
}

static mt_err_t i2c_wait_addr(I2C_TypeDef *i2c, uint32_t start_ms, uint32_t timeout_ms)
{
	while (LL_I2C_IsActiveFlag_ADDR(i2c) == 0U)
	{
		if (LL_I2C_IsActiveFlag_AF(i2c) != 0U)
		{
			LL_I2C_ClearFlag_AF(i2c);
			LL_I2C_GenerateStopCondition(i2c);
			return MINI_ERR_IO;
		}
		if (i2c_timeout(start_ms, timeout_ms))
		{
			LL_I2C_GenerateStopCondition(i2c);
			return MINI_ERR_TIMEOUT;
		}
	}
	return MINI_OK;
}

static mt_err_t i2c_wait_txe(I2C_TypeDef *i2c, uint32_t start_ms, uint32_t timeout_ms)
{
	while (LL_I2C_IsActiveFlag_TXE(i2c) == 0U)
	{
		if (LL_I2C_IsActiveFlag_AF(i2c) != 0U)
		{
			LL_I2C_ClearFlag_AF(i2c);
			LL_I2C_GenerateStopCondition(i2c);
			return MINI_ERR_IO;
		}
		if (i2c_timeout(start_ms, timeout_ms))
		{
			LL_I2C_GenerateStopCondition(i2c);
			return MINI_ERR_TIMEOUT;
		}
	}
	return MINI_OK;
}

static mt_err_t i2c_wait_btf(I2C_TypeDef *i2c, uint32_t start_ms, uint32_t timeout_ms)
{
	while (LL_I2C_IsActiveFlag_BTF(i2c) == 0U)
	{
		if (LL_I2C_IsActiveFlag_AF(i2c) != 0U)
		{
			LL_I2C_ClearFlag_AF(i2c);
			LL_I2C_GenerateStopCondition(i2c);
			return MINI_ERR_IO;
		}
		if (i2c_timeout(start_ms, timeout_ms))
		{
			LL_I2C_GenerateStopCondition(i2c);
			return MINI_ERR_TIMEOUT;
		}
	}
	return MINI_OK;
}

static mt_err_t i2c_wait_rxne(I2C_TypeDef *i2c, uint32_t start_ms, uint32_t timeout_ms)
{
	while (LL_I2C_IsActiveFlag_RXNE(i2c) == 0U)
	{
		if (i2c_timeout(start_ms, timeout_ms))
		{
			LL_I2C_GenerateStopCondition(i2c);
			return MINI_ERR_TIMEOUT;
		}
	}
	return MINI_OK;
}

static void i2c_apply_device_cfg(struct hal_i2c_bus_host	    *host,
				 const struct hal_i2c_device_config *dev_cfg)
{
	I2C_TypeDef	  *i2c = (I2C_TypeDef *)host->i2c;
	LL_I2C_InitTypeDef init;
	uint32_t	   own_addr;

	if (host->hw_inited && (memcmp(&host->active_cfg, dev_cfg, sizeof(*dev_cfg)) == 0))
		return;

	LL_I2C_Disable(i2c);
	LL_I2C_StructInit(&init);
	init.PeripheralMode = (host->cfg.mode != 0U) ? host->cfg.mode : LL_I2C_MODE_I2C;
	init.ClockSpeed	    = (dev_cfg->clock_speed_hz != 0U) ? dev_cfg->clock_speed_hz : 100000U;
	init.DutyCycle	 = (dev_cfg->duty_cycle != 0U) ? dev_cfg->duty_cycle : LL_I2C_DUTYCYCLE_2;
	own_addr	 = (dev_cfg->own_address != 0U) ? dev_cfg->own_address : dev_cfg->address;
	init.OwnAddress1 = (own_addr << 1);
	init.TypeAcknowledge = LL_I2C_ACK;
	init.OwnAddrSize     = LL_I2C_OWNADDRESS1_7BIT;
	(void)LL_I2C_Init(i2c, &init);

	if (dev_cfg->pec_enable != 0U)
		LL_I2C_EnableSMBusPEC(i2c);

	LL_I2C_Enable(i2c);
	host->active_cfg = *dev_cfg;
	host->hw_inited	 = true;
}

static mt_err_t i2c_master_write_core(I2C_TypeDef *i2c, uint8_t addr7, const uint8_t *tx,
				      size_t len, bool send_stop, uint32_t start_ms,
				      uint32_t timeout_ms)
{
	mt_err_t ret;

	LL_I2C_GenerateStartCondition(i2c);
	ret = i2c_wait_sb(i2c, start_ms, timeout_ms);
	if (ret != MINI_OK)
		return ret;

	LL_I2C_TransmitData8(i2c, (uint8_t)(addr7 << 1));
	ret = i2c_wait_addr(i2c, start_ms, timeout_ms);
	if (ret != MINI_OK)
		return ret;
	LL_I2C_ClearFlag_ADDR(i2c);

	for (size_t i = 0U; i < len; i++)
	{
		ret = i2c_wait_txe(i2c, start_ms, timeout_ms);
		if (ret != MINI_OK)
			return ret;
		LL_I2C_TransmitData8(i2c, tx[i]);
	}

	ret = i2c_wait_btf(i2c, start_ms, timeout_ms);
	if (ret != MINI_OK)
		return ret;

	if (send_stop)
		LL_I2C_GenerateStopCondition(i2c);

	return MINI_OK;
}

static mt_err_t i2c_master_read_core(I2C_TypeDef *i2c, uint8_t addr7, uint8_t *rx, size_t len,
				     uint32_t start_ms, uint32_t timeout_ms)
{
	mt_err_t ret;

	LL_I2C_AcknowledgeNextData(i2c, LL_I2C_ACK);
	LL_I2C_GenerateStartCondition(i2c);
	ret = i2c_wait_sb(i2c, start_ms, timeout_ms);
	if (ret != MINI_OK)
		return ret;

	LL_I2C_TransmitData8(i2c, (uint8_t)((addr7 << 1) | 0x01U));
	ret = i2c_wait_addr(i2c, start_ms, timeout_ms);
	if (ret != MINI_OK)
		return ret;

	if (len == 1U)
	{
		LL_I2C_AcknowledgeNextData(i2c, LL_I2C_NACK);
		LL_I2C_ClearFlag_ADDR(i2c);
		LL_I2C_GenerateStopCondition(i2c);
		ret = i2c_wait_rxne(i2c, start_ms, timeout_ms);
		if (ret != MINI_OK)
			return ret;
		rx[0] = LL_I2C_ReceiveData8(i2c);
	}
	else
	{
		LL_I2C_ClearFlag_ADDR(i2c);
		for (size_t i = 0U; i < len; i++)
		{
			if (i == (len - 1U))
			{
				LL_I2C_AcknowledgeNextData(i2c, LL_I2C_NACK);
				LL_I2C_GenerateStopCondition(i2c);
			}
			ret = i2c_wait_rxne(i2c, start_ms, timeout_ms);
			if (ret != MINI_OK)
			{
				LL_I2C_AcknowledgeNextData(i2c, LL_I2C_ACK);
				return ret;
			}
			rx[i] = LL_I2C_ReceiveData8(i2c);
		}
	}

	LL_I2C_AcknowledgeNextData(i2c, LL_I2C_ACK);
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
		LL_I2C_DisableDMAReq_TX((I2C_TypeDef *)host->i2c);
		LL_I2C_DisableDMAReq_RX((I2C_TypeDef *)host->i2c);
		LL_I2C_Disable((I2C_TypeDef *)host->i2c);
		(void)LL_I2C_DeInit((I2C_TypeDef *)host->i2c);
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
		i2c_clk_enable(host->i2c, host->cfg.i2c_clk_periph);
		i2c_pin_apply(&host->cfg.scl);
		i2c_pin_apply(&host->cfg.sda);
		if (host->cfg.smbus_alert_enable != 0U)
			i2c_pin_apply(&host->cfg.smbus_alert);

		if ((host->cfg.it_enable != 0U) && (host->cfg.irqn >= 0))
		{
			NVIC_SetPriority((IRQn_Type)host->cfg.irqn, host->cfg.irq_priority);
			NVIC_EnableIRQ((IRQn_Type)host->cfg.irqn);
		}
		host->bus_ready = true;
	}

	i2c_apply_device_cfg(host, &pdev->cfg);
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
		LL_I2C_Disable((I2C_TypeDef *)host->i2c);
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

	while (LL_I2C_IsActiveFlag_BUSY(i2c) != 0U)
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

	while (LL_I2C_IsActiveFlag_BUSY(i2c) != 0U)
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

	while (LL_I2C_IsActiveFlag_BUSY(i2c) != 0U)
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
	uint32_t			 ch;
	LL_DMA_InitTypeDef		 dma_init;
	uint32_t			 start;
	mt_err_t			 ret;

	if ((pdev == NULL) || (pdev->ctlr == NULL) || ((len > 0U) && (tx == NULL)))
		return MINI_ERR_INVAL;
	if (len == 0U)
		return MINI_OK;

	dma_cfg = &pdev->ctlr->cfg.dma_tx;
	if ((dma_cfg->dma_enable == 0U) || (dma_cfg->dma_handle == 0U))
		return MINI_ERR_NOTSUPP;
	if (len > 0xFFFFU)
		return MINI_ERR_INVAL;

	ch = f103_dma1_resolve_channel((dma_cfg->dma_channel != 0U) ? dma_cfg->dma_channel
								    : dma_cfg->dma_stream);
	if (ch == 0U)
		return MINI_ERR_INVAL;

	i2c_apply_device_cfg(pdev->ctlr, &pdev->cfg);
	i2c   = (I2C_TypeDef *)pdev->ctlr->i2c;
	start = mini_time_ms();

	LL_AHB1_GRP1_EnableClock(LL_AHB1_GRP1_PERIPH_DMA1);
	LL_DMA_DisableChannel(DMA1, ch);
	f103_dma1_clear_flags(ch);

	LL_DMA_StructInit(&dma_init);
	dma_init.PeriphOrM2MSrcAddress	= LL_I2C_DMA_GetRegAddr(i2c);
	dma_init.MemoryOrM2MDstAddress	= (uint32_t)(uintptr_t)tx;
	dma_init.Direction		= LL_DMA_DIRECTION_MEMORY_TO_PERIPH;
	dma_init.Mode			= LL_DMA_MODE_NORMAL;
	dma_init.PeriphOrM2MSrcIncMode	= LL_DMA_PERIPH_NOINCREMENT;
	dma_init.MemoryOrM2MDstIncMode	= LL_DMA_MEMORY_INCREMENT;
	dma_init.PeriphOrM2MSrcDataSize = LL_DMA_PDATAALIGN_BYTE;
	dma_init.MemoryOrM2MDstDataSize = LL_DMA_MDATAALIGN_BYTE;
	dma_init.NbData			= (uint32_t)len;
	dma_init.Priority		= dma_cfg->dma_priority;
	(void)LL_DMA_Init(DMA1, ch, &dma_init);

	while (LL_I2C_IsActiveFlag_BUSY(i2c) != 0U)
	{
		if (i2c_timeout(start, timeout_ms))
			return MINI_ERR_TIMEOUT;
	}

	LL_I2C_GenerateStartCondition(i2c);
	ret = i2c_wait_sb(i2c, start, timeout_ms);
	if (ret != MINI_OK)
		return ret;

	LL_I2C_TransmitData8(i2c, (uint8_t)(pdev->cfg.address << 1));
	ret = i2c_wait_addr(i2c, start, timeout_ms);
	if (ret != MINI_OK)
		return ret;
	LL_I2C_ClearFlag_ADDR(i2c);

	LL_I2C_EnableDMAReq_TX(i2c);
	LL_DMA_EnableChannel(DMA1, ch);

	while (LL_DMA_GetDataLength(DMA1, ch) != 0U)
	{
		if (i2c_timeout(start, timeout_ms))
		{
			LL_DMA_DisableChannel(DMA1, ch);
			LL_I2C_DisableDMAReq_TX(i2c);
			LL_I2C_GenerateStopCondition(i2c);
			return MINI_ERR_TIMEOUT;
		}
	}

	ret = i2c_wait_btf(i2c, start, timeout_ms);
	LL_DMA_DisableChannel(DMA1, ch);
	LL_I2C_DisableDMAReq_TX(i2c);
	LL_I2C_GenerateStopCondition(i2c);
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
	uint32_t			 ch;
	LL_DMA_InitTypeDef		 dma_init;
	uint32_t			 start;
	mt_err_t			 ret;

	if ((pdev == NULL) || (pdev->ctlr == NULL) || ((len > 0U) && (rx == NULL)))
		return MINI_ERR_INVAL;
	if (len == 0U)
		return MINI_OK;

	dma_cfg = &pdev->ctlr->cfg.dma_rx;
	if ((dma_cfg->dma_enable == 0U) || (dma_cfg->dma_handle == 0U))
		return MINI_ERR_NOTSUPP;
	if (len == 1U)
		return hal_i2c_read(pdev, rx, len, timeout_ms);
	if (len > 0xFFFFU)
		return MINI_ERR_INVAL;

	ch = f103_dma1_resolve_channel((dma_cfg->dma_channel != 0U) ? dma_cfg->dma_channel
								    : dma_cfg->dma_stream);
	if (ch == 0U)
		return MINI_ERR_INVAL;

	i2c_apply_device_cfg(pdev->ctlr, &pdev->cfg);
	i2c   = (I2C_TypeDef *)pdev->ctlr->i2c;
	start = mini_time_ms();

	LL_AHB1_GRP1_EnableClock(LL_AHB1_GRP1_PERIPH_DMA1);
	LL_DMA_DisableChannel(DMA1, ch);
	f103_dma1_clear_flags(ch);

	LL_DMA_StructInit(&dma_init);
	dma_init.PeriphOrM2MSrcAddress	= LL_I2C_DMA_GetRegAddr(i2c);
	dma_init.MemoryOrM2MDstAddress	= (uint32_t)(uintptr_t)rx;
	dma_init.Direction		= LL_DMA_DIRECTION_PERIPH_TO_MEMORY;
	dma_init.Mode			= LL_DMA_MODE_NORMAL;
	dma_init.PeriphOrM2MSrcIncMode	= LL_DMA_PERIPH_NOINCREMENT;
	dma_init.MemoryOrM2MDstIncMode	= LL_DMA_MEMORY_INCREMENT;
	dma_init.PeriphOrM2MSrcDataSize = LL_DMA_PDATAALIGN_BYTE;
	dma_init.MemoryOrM2MDstDataSize = LL_DMA_MDATAALIGN_BYTE;
	dma_init.NbData			= (uint32_t)len;
	dma_init.Priority		= dma_cfg->dma_priority;
	(void)LL_DMA_Init(DMA1, ch, &dma_init);

	while (LL_I2C_IsActiveFlag_BUSY(i2c) != 0U)
	{
		if (i2c_timeout(start, timeout_ms))
			return MINI_ERR_TIMEOUT;
	}

	LL_I2C_AcknowledgeNextData(i2c, LL_I2C_ACK);
	LL_I2C_EnableLastDMA(i2c);
	LL_I2C_GenerateStartCondition(i2c);
	ret = i2c_wait_sb(i2c, start, timeout_ms);
	if (ret != MINI_OK)
	{
		LL_I2C_DisableLastDMA(i2c);
		return ret;
	}

	LL_I2C_TransmitData8(i2c, (uint8_t)((pdev->cfg.address << 1) | 0x01U));
	ret = i2c_wait_addr(i2c, start, timeout_ms);
	if (ret != MINI_OK)
	{
		LL_I2C_DisableLastDMA(i2c);
		return ret;
	}
	LL_I2C_ClearFlag_ADDR(i2c);

	LL_I2C_EnableDMAReq_RX(i2c);
	LL_DMA_EnableChannel(DMA1, ch);

	while (LL_DMA_GetDataLength(DMA1, ch) != 0U)
	{
		if (i2c_timeout(start, timeout_ms))
		{
			LL_DMA_DisableChannel(DMA1, ch);
			LL_I2C_DisableDMAReq_RX(i2c);
			LL_I2C_DisableLastDMA(i2c);
			LL_I2C_GenerateStopCondition(i2c);
			return MINI_ERR_TIMEOUT;
		}
	}

	LL_DMA_DisableChannel(DMA1, ch);
	LL_I2C_DisableDMAReq_RX(i2c);
	LL_I2C_DisableLastDMA(i2c);
	LL_I2C_GenerateStopCondition(i2c);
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

	while (LL_I2C_IsActiveFlag_BUSY(i2c) != 0U)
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
	uint32_t     own_addr;

	if ((pdev == NULL) || (pdev->ctlr == NULL) || (len == 0U))
		return MINI_ERR_INVAL;
	own_addr = (pdev->cfg.own_address != 0U) ? pdev->cfg.own_address : pdev->cfg.address;
	if (own_addr == 0U)
		return MINI_ERR_INVAL;

	i2c_apply_device_cfg(pdev->ctlr, &pdev->cfg);
	i2c   = (I2C_TypeDef *)pdev->ctlr->i2c;
	start = mini_time_ms();

	LL_I2C_AcknowledgeNextData(i2c, LL_I2C_ACK);
	while (LL_I2C_IsActiveFlag_ADDR(i2c) == 0U)
	{
		if (i2c_timeout(start, timeout_ms))
			return MINI_ERR_TIMEOUT;
	}
	bool is_tx = ((i2c->SR2 & I2C_SR2_TRA) != 0U);
	LL_I2C_ClearFlag_ADDR(i2c);

	if (is_tx)
	{
		if (tx == NULL)
			return MINI_ERR_INVAL;
		for (size_t i = 0U; i < len; i++)
		{
			while (LL_I2C_IsActiveFlag_TXE(i2c) == 0U)
			{
				if (LL_I2C_IsActiveFlag_AF(i2c) != 0U)
				{
					LL_I2C_ClearFlag_AF(i2c);
					return MINI_OK;
				}
				if (i2c_timeout(start, timeout_ms))
					return MINI_ERR_TIMEOUT;
			}
			LL_I2C_TransmitData8(i2c, tx[i]);
		}
		LL_I2C_ClearFlag_AF(i2c);
		return MINI_OK;
	}

	if (rx == NULL)
		return MINI_ERR_INVAL;
	for (size_t i = 0U; i < len; i++)
	{
		while (LL_I2C_IsActiveFlag_RXNE(i2c) == 0U)
		{
			if (i2c_timeout(start, timeout_ms))
				return MINI_ERR_TIMEOUT;
		}
		rx[i] = LL_I2C_ReceiveData8(i2c);
	}
	if (LL_I2C_IsActiveFlag_STOP(i2c) != 0U)
		LL_I2C_ClearFlag_STOP(i2c);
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
	if ((pdev == NULL) || (data == NULL) || (len == 0U))
		return MINI_ERR_INVAL;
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

	if ((pdev == NULL) || (pdev->ctlr == NULL) || (rx_data == NULL) || (rx_cap == 0U) ||
	    (trans_len == NULL))
		return MINI_ERR_INVAL;

	*trans_len = 0U;
	i2c_apply_device_cfg(pdev->ctlr, &pdev->cfg);
	i2c   = (I2C_TypeDef *)pdev->ctlr->i2c;
	start = mini_time_ms();

	LL_I2C_AcknowledgeNextData(i2c, LL_I2C_ACK);
	while (LL_I2C_IsActiveFlag_ADDR(i2c) == 0U)
	{
		if (i2c_timeout(start, timeout_ms))
			return MINI_ERR_TIMEOUT;
	}
	LL_I2C_ClearFlag_ADDR(i2c);

	while (got < rx_cap)
	{
		if (LL_I2C_IsActiveFlag_RXNE(i2c) != 0U)
		{
			rx_data[got++] = LL_I2C_ReceiveData8(i2c);
			continue;
		}
		if (LL_I2C_IsActiveFlag_STOP(i2c) != 0U)
		{
			LL_I2C_ClearFlag_STOP(i2c);
			break;
		}
		if (i2c_timeout(start, timeout_ms))
			return MINI_ERR_TIMEOUT;
	}

	*trans_len = got;
	return MINI_OK;
}
