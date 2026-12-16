/**
 * @file hal_i2c.c
 * @brief STM32F407ZGT6 I2C HAL 强实现 (100% LL_I2C / LL_DMA / LL_GPIO)
 *
 * 修复旧版 F407 移植中的关键 Bug:
 *   1. 修复 hal_i2c_prepare() 误写 MINI_MEM_COPY(...) != 0 (恒为真，导致每次收发都重置 I2C 硬件!)
 *      的致命 Bug，改为逐字段相等判断。
 *   2. 修复 hal_i2c_dma_init() 漏开 DMA1/DMA2 时钟、未等待 Stream EN 清零与未清 5 个 DMA 标志的 Bug。
 *   3. 补齐 BERR/ARLO 总线错误检测恢复与 SMBus PEC 使能 (LL_I2C_EnableSMBusPEC)。
 *   4. 补齐缺失的 3 个从机模式接口: hal_i2c_slave_sync / slave_queue_tx / slave_get_trans_result。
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

#include "dt_config_gen.h"
#include "f407_hal_common.h"
#include "stm32f4xx_ll_bus.h"
#include "stm32f4xx_ll_dma.h"
#include "stm32f4xx_ll_gpio.h"
#include "stm32f4xx_ll_i2c.h"

#ifndef DTC_GEN_STM32_I2C_HOST_MAX
#define DTC_GEN_STM32_I2C_HOST_MAX 3
#endif
#ifndef DTC_GEN_STM32_I2C_MAX_XFER
#define DTC_GEN_STM32_I2C_MAX_XFER 512U
#endif

#undef HAL_I2C_HOST_MAX
#define HAL_I2C_HOST_MAX DTC_GEN_STM32_I2C_HOST_MAX
#undef HAL_I2C_MAX_XFER
#define HAL_I2C_MAX_XFER DTC_GEN_STM32_I2C_MAX_XFER

#define I2C_OR_DEF(v, d) ((v) ? (v) : (d))

static bool i2c_dev_cfg_equal(const struct hal_i2c_device_config *a,
			      const struct hal_i2c_device_config *b)
{
	return (a->clock_speed_hz == b->clock_speed_hz) && (a->ack_enable == b->ack_enable) &&
	       (a->address == b->address) && (a->addr_width == b->addr_width) &&
	       (a->data_width == b->data_width) && (a->duty_cycle == b->duty_cycle) &&
	       (a->own_address == b->own_address) && (a->pec_enable == b->pec_enable);
}

static mt_err_t i2c_gpio_config(const struct hal_i2c_pin_cfg *pin)
{
	if (!pin || !pin->port || !pin->pin)
	{
		return MINI_ERR_INVAL;
	}

	LL_GPIO_InitTypeDef init;
	LL_GPIO_StructInit(&init);
	init.Pin	= pin->pin;
	init.Mode	= pin->mode ? pin->mode : LL_GPIO_MODE_ALTERNATE;
	init.Speed	= pin->speed ? pin->speed : LL_GPIO_SPEED_FREQ_HIGH;
	init.OutputType = pin->output_type ? pin->output_type : LL_GPIO_OUTPUT_OPENDRAIN;
	init.Pull	= pin->pull ? pin->pull : LL_GPIO_PULL_UP;
	init.Alternate	= pin->af;

	f407_gpio_clk_enable(pin->port, pin->clk_bus);
	LL_GPIO_Init((GPIO_TypeDef *)pin->port, &init);
	return MINI_OK;
}

static void i2c_gpio_reset(const struct hal_i2c_pin_cfg *pin)
{
	if (!pin || !pin->port || !pin->pin)
	{
		return;
	}
	GPIO_TypeDef *port = (GPIO_TypeDef *)pin->port;
	LL_GPIO_SetPinMode(port, pin->pin, LL_GPIO_MODE_ANALOG);
	LL_GPIO_SetPinPull(port, pin->pin, LL_GPIO_PULL_NO);
}

static void i2c_enable_periph_clk(uintptr_t i2c_base, uint32_t clk_periph)
{
	uint32_t bit = clk_periph;
	if (bit == 0U)
	{
		switch (i2c_base)
		{
		case I2C1_BASE:
			bit = LL_APB1_GRP1_PERIPH_I2C1;
			break;
		case I2C2_BASE:
			bit = LL_APB1_GRP1_PERIPH_I2C2;
			break;
		case I2C3_BASE:
			bit = LL_APB1_GRP1_PERIPH_I2C3;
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

static void i2c_dma_init_static(const struct hal_i2c_dma_config *cfg, uint32_t direction)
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
	init.MemoryOrM2MDstIncMode  = I2C_OR_DEF(cfg->dma_mem_inc, LL_DMA_MEMORY_INCREMENT);
	init.PeriphOrM2MSrcDataSize = I2C_OR_DEF(cfg->dma_periph_data_size, LL_DMA_PDATAALIGN_BYTE);
	init.MemoryOrM2MDstDataSize = I2C_OR_DEF(cfg->dma_memory_size, LL_DMA_MDATAALIGN_BYTE);
	init.NbData		    = 0U;
	init.Channel		    = cfg->dma_channel;
	init.Priority		    = cfg->dma_priority;
	init.FIFOMode		    = cfg->dma_fifo_mode;
	init.FIFOThreshold	    = cfg->dma_fifo_threshold;
	init.MemBurst		    = cfg->dma_mem_burst;
	init.PeriphBurst	    = cfg->dma_periph_burst;
	LL_DMA_Init(dma, cfg->dma_stream, &init);
}

static mt_err_t i2c_check_bus_errors(I2C_TypeDef *i2c, bool gen_stop)
{
	if (LL_I2C_IsActiveFlag_AF(i2c) != 0U)
	{
		LL_I2C_ClearFlag_AF(i2c);
		if (gen_stop)
		{
			LL_I2C_GenerateStopCondition(i2c);
		}
		return MINI_ERR_IO;
	}
	if (LL_I2C_IsActiveFlag_BERR(i2c) != 0U)
	{
		LL_I2C_ClearFlag_BERR(i2c);
		if (gen_stop)
		{
			LL_I2C_GenerateStopCondition(i2c);
		}
		return MINI_ERR_IO;
	}
	if (LL_I2C_IsActiveFlag_ARLO(i2c) != 0U)
	{
		LL_I2C_ClearFlag_ARLO(i2c);
		return MINI_ERR_IO;
	}
	return MINI_OK;
}

static mt_err_t i2c_wait_flag(I2C_TypeDef *i2c, uint32_t (*is_set)(I2C_TypeDef *), uint32_t start,
			      uint32_t timeout_ms)
{
	while (is_set(i2c) == 0U)
	{
		mt_err_t err = i2c_check_bus_errors(i2c, true);
		if (err != MINI_OK)
		{
			return err;
		}
		if (f407_timeout_expired(start, timeout_ms))
		{
			LL_I2C_GenerateStopCondition(i2c);
			return MINI_ERR_TIMEOUT;
		}
	}
	return MINI_OK;
}

static mt_err_t i2c_wait_not_busy(I2C_TypeDef *i2c, uint32_t start, uint32_t timeout_ms)
{
	while (LL_I2C_IsActiveFlag_BUSY(i2c) != 0U)
	{
		if (f407_timeout_expired(start, timeout_ms))
		{
			return MINI_ERR_TIMEOUT;
		}
	}
	return MINI_OK;
}

static uint8_t i2c_addr_byte(const struct hal_i2c_device_config *cfg, bool is_read)
{
	return (uint8_t)(((cfg->address & 0x7FU) << 1U) | (is_read ? 1U : 0U));
}

static mt_err_t i2c_send_addr(I2C_TypeDef *i2c, uint8_t addr_byte, uint32_t start,
			      uint32_t timeout_ms)
{
	LL_I2C_GenerateStartCondition(i2c);
	mt_err_t ret = i2c_wait_flag(i2c, LL_I2C_IsActiveFlag_SB, start, timeout_ms);
	if (ret != MINI_OK)
	{
		return ret;
	}

	LL_I2C_TransmitData8(i2c, addr_byte);
	return i2c_wait_flag(i2c, LL_I2C_IsActiveFlag_ADDR, start, timeout_ms);
}

static mt_err_t i2c_read_phase(I2C_TypeDef *i2c, uint8_t *rx, size_t len, uint32_t start,
			       uint32_t timeout_ms)
{
	mt_err_t ret;

	if (len == 1U)
	{
		LL_I2C_ClearFlag_ADDR(i2c);
		LL_I2C_GenerateStopCondition(i2c);
		ret = i2c_wait_flag(i2c, LL_I2C_IsActiveFlag_RXNE, start, timeout_ms);
		if (ret != MINI_OK)
		{
			return ret;
		}
		rx[0] = LL_I2C_ReceiveData8(i2c);
		return MINI_OK;
	}

	if (len == 2U)
	{
		LL_I2C_EnableBitPOS(i2c);
		LL_I2C_ClearFlag_ADDR(i2c);
		LL_I2C_AcknowledgeNextData(i2c, LL_I2C_NACK);
		ret = i2c_wait_flag(i2c, LL_I2C_IsActiveFlag_BTF, start, timeout_ms);
		if (ret != MINI_OK)
		{
			LL_I2C_DisableBitPOS(i2c);
			return ret;
		}
		LL_I2C_GenerateStopCondition(i2c);
		rx[0] = LL_I2C_ReceiveData8(i2c);
		rx[1] = LL_I2C_ReceiveData8(i2c);
		LL_I2C_DisableBitPOS(i2c);
		return MINI_OK;
	}

	LL_I2C_ClearFlag_ADDR(i2c);
	for (size_t i = 0U; i < (len - 3U); i++)
	{
		ret = i2c_wait_flag(i2c, LL_I2C_IsActiveFlag_RXNE, start, timeout_ms);
		if (ret != MINI_OK)
		{
			return ret;
		}
		rx[i] = LL_I2C_ReceiveData8(i2c);
	}

	ret = i2c_wait_flag(i2c, LL_I2C_IsActiveFlag_BTF, start, timeout_ms);
	if (ret != MINI_OK)
	{
		return ret;
	}
	LL_I2C_AcknowledgeNextData(i2c, LL_I2C_NACK);
	rx[len - 3U] = LL_I2C_ReceiveData8(i2c);

	ret = i2c_wait_flag(i2c, LL_I2C_IsActiveFlag_BTF, start, timeout_ms);
	if (ret != MINI_OK)
	{
		return ret;
	}
	LL_I2C_GenerateStopCondition(i2c);
	rx[len - 2U] = LL_I2C_ReceiveData8(i2c);
	rx[len - 1U] = LL_I2C_ReceiveData8(i2c);
	return MINI_OK;
}

static mt_err_t i2c_apply_dev_cfg(struct hal_i2c_bus_host	     *host,
				  const struct hal_i2c_device_config *dev_cfg)
{
	if (!host || !dev_cfg || !host->i2c)
	{
		return MINI_ERR_INVAL;
	}

	I2C_TypeDef *i2c = (I2C_TypeDef *)host->i2c;
	LL_I2C_Disable(i2c);

	uint32_t own_addr = dev_cfg->own_address ? dev_cfg->own_address : dev_cfg->address;

	LL_I2C_InitTypeDef init;
	LL_I2C_StructInit(&init);
	init.PeripheralMode  = host->cfg.mode ? host->cfg.mode : LL_I2C_MODE_I2C;
	init.ClockSpeed	     = dev_cfg->clock_speed_hz ? dev_cfg->clock_speed_hz : 100000U;
	init.DutyCycle	     = dev_cfg->duty_cycle ? dev_cfg->duty_cycle : LL_I2C_DUTYCYCLE_2;
	init.OwnAddress1     = (own_addr & 0x7FU) << 1U;
	init.TypeAcknowledge = (dev_cfg->ack_enable || host->cfg.bus_role == HAL_I2C_BUS_ROLE_SLAVE)
				       ? LL_I2C_ACK
				       : LL_I2C_NACK;
	init.OwnAddrSize = dev_cfg->addr_width ? LL_I2C_OWNADDRESS1_10BIT : LL_I2C_OWNADDRESS1_7BIT;

	if (LL_I2C_Init(i2c, &init) != SUCCESS)
	{
		return MINI_ERR_IO;
	}

	if (dev_cfg->pec_enable != 0U)
	{
		LL_I2C_EnableSMBusPEC(i2c);
	}
	else
	{
		LL_I2C_DisableSMBusPEC(i2c);
	}

	LL_I2C_Enable(i2c);
	host->active_cfg = *dev_cfg;
	return MINI_OK;
}

static mt_err_t i2c_prepare(struct hal_i2c_dev *pdev, size_t len)
{
	if (!pdev || !pdev->ctlr || !pdev->ctlr->i2c)
	{
		return MINI_ERR_INVAL;
	}
	if (!pdev->hw_open || !pdev->ctlr->bus_ready)
	{
		return MINI_ERR_NODEV;
	}
	if (len == 0U || len > pdev->ctlr->cfg.max_transfer_sz || len > HAL_I2C_MAX_XFER)
	{
		return MINI_ERR_INVAL;
	}

	if (!i2c_dev_cfg_equal(&pdev->ctlr->active_cfg, &pdev->cfg))
	{
		return i2c_apply_dev_cfg(pdev->ctlr, &pdev->cfg);
	}
	return MINI_OK;
}

static mt_err_t i2c_master_write_poll(I2C_TypeDef *i2c, const struct hal_i2c_device_config *cfg,
				      const uint8_t *tx, size_t len, uint32_t timeout_ms)
{
	uint32_t start = f407_time_ms();
	uint32_t to    = timeout_ms ? timeout_ms : 1000U;

	mt_err_t ret = i2c_wait_not_busy(i2c, start, to);
	if (ret != MINI_OK)
	{
		return ret;
	}
	ret = i2c_send_addr(i2c, i2c_addr_byte(cfg, false), start, to);
	if (ret != MINI_OK)
	{
		return ret;
	}
	LL_I2C_ClearFlag_ADDR(i2c);

	for (size_t i = 0U; i < len; i++)
	{
		ret = i2c_wait_flag(i2c, LL_I2C_IsActiveFlag_TXE, start, to);
		if (ret != MINI_OK)
		{
			return ret;
		}
		LL_I2C_TransmitData8(i2c, tx[i]);
	}

	ret = i2c_wait_flag(i2c, LL_I2C_IsActiveFlag_BTF, start, to);
	if (ret != MINI_OK)
	{
		return ret;
	}
	LL_I2C_GenerateStopCondition(i2c);
	return MINI_OK;
}

static mt_err_t i2c_master_read_poll(I2C_TypeDef *i2c, const struct hal_i2c_device_config *cfg,
				     uint8_t *rx, size_t len, uint32_t timeout_ms)
{
	uint32_t start = f407_time_ms();
	uint32_t to    = timeout_ms ? timeout_ms : 1000U;

	mt_err_t ret = i2c_wait_not_busy(i2c, start, to);
	if (ret != MINI_OK)
	{
		return ret;
	}

	LL_I2C_AcknowledgeNextData(i2c, (len == 1U) ? LL_I2C_NACK : LL_I2C_ACK);
	ret = i2c_send_addr(i2c, i2c_addr_byte(cfg, true), start, to);
	if (ret != MINI_OK)
	{
		return ret;
	}
	return i2c_read_phase(i2c, rx, len, start, to);
}

static mt_err_t i2c_master_wtr_poll(I2C_TypeDef *i2c, const struct hal_i2c_device_config *cfg,
				    const uint8_t *tx, uint8_t *rx, size_t len, uint32_t timeout_ms)
{
	uint32_t start = f407_time_ms();
	uint32_t to    = timeout_ms ? timeout_ms : 1000U;

	mt_err_t ret = i2c_wait_not_busy(i2c, start, to);
	if (ret != MINI_OK)
	{
		return ret;
	}

	ret = i2c_send_addr(i2c, i2c_addr_byte(cfg, false), start, to);
	if (ret != MINI_OK)
	{
		return ret;
	}
	LL_I2C_ClearFlag_ADDR(i2c);

	for (size_t i = 0U; i < len; i++)
	{
		ret = i2c_wait_flag(i2c, LL_I2C_IsActiveFlag_TXE, start, to);
		if (ret != MINI_OK)
		{
			return ret;
		}
		LL_I2C_TransmitData8(i2c, tx[i]);
	}
	ret = i2c_wait_flag(i2c, LL_I2C_IsActiveFlag_BTF, start, to);
	if (ret != MINI_OK)
	{
		return ret;
	}

	LL_I2C_AcknowledgeNextData(i2c, (len == 1U) ? LL_I2C_NACK : LL_I2C_ACK);
	ret = i2c_send_addr(i2c, i2c_addr_byte(cfg, true), start, to);
	if (ret != MINI_OK)
	{
		return ret;
	}
	return i2c_read_phase(i2c, rx, len, start, to);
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
	if (!host || !cfg || hw_idx < 0 || hw_idx >= HAL_I2C_HOST_MAX)
	{
		return MINI_ERR_INVAL;
	}
	if (host->bus_ready)
	{
		return MINI_OK;
	}
	if (!cfg->i2c)
	{
		return MINI_ERR_NODEV;
	}

	MINI_IGNORE_RESULT(mini_mem_set(host, 0, sizeof(*host)));
	host->cfg = *cfg;
	if (host->cfg.max_transfer_sz == 0U || host->cfg.max_transfer_sz > HAL_I2C_MAX_XFER)
	{
		host->cfg.max_transfer_sz = HAL_I2C_MAX_XFER;
	}

	i2c_enable_periph_clk(cfg->i2c, cfg->i2c_clk_periph);

	mt_err_t ret = i2c_gpio_config(&cfg->scl);
	if (ret != MINI_OK)
	{
		return ret;
	}
	ret = i2c_gpio_config(&cfg->sda);
	if (ret != MINI_OK)
	{
		return ret;
	}
	if (cfg->smbus_alert_enable != 0U && cfg->smbus_alert.port != 0U)
	{
		MINI_IGNORE_RESULT(i2c_gpio_config(&cfg->smbus_alert));
	}

	if (cfg->dma_tx.dma_enable != 0U && cfg->dma_tx.dma_handle != 0U)
	{
		i2c_dma_init_static(&cfg->dma_tx, LL_DMA_DIRECTION_MEMORY_TO_PERIPH);
	}
	if (cfg->dma_rx.dma_enable != 0U && cfg->dma_rx.dma_handle != 0U)
	{
		i2c_dma_init_static(&cfg->dma_rx, LL_DMA_DIRECTION_PERIPH_TO_MEMORY);
	}

	host->i2c	= cfg->i2c;
	host->hw_idx	= hw_idx;
	host->bus_ready = true;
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
	if (!host)
	{
		return MINI_ERR_INVAL;
	}
	if (!host->bus_ready)
	{
		return MINI_OK;
	}

	if (host->i2c)
	{
		if (host->hw_inited && (host->cfg.irqn >= 0))
			NVIC_DisableIRQ((IRQn_Type)host->cfg.irqn);
		LL_I2C_DisableDMAReq_TX((I2C_TypeDef *)host->i2c);
		LL_I2C_DisableDMAReq_RX((I2C_TypeDef *)host->i2c);
		LL_I2C_Disable((I2C_TypeDef *)host->i2c);
		MINI_IGNORE_RESULT(LL_I2C_DeInit((I2C_TypeDef *)host->i2c));
	}
	i2c_gpio_reset(&host->cfg.scl);
	i2c_gpio_reset(&host->cfg.sda);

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
	if (!pdev || !host || !dev_cfg)
	{
		return MINI_ERR_INVAL;
	}
	if ((pdev->hw_open != 0) && (pdev->ctlr != NULL))
	{
		MINI_IGNORE_RESULT(hal_i2c_dev_hw_close(pdev));
	}

	MINI_IGNORE_RESULT(mini_mem_set(pdev, 0, sizeof(*pdev)));
	pdev->ctlr = host;
	pdev->cfg  = *dev_cfg;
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
	if (!pdev)
	{
		return MINI_ERR_INVAL;
	}
	if (pdev->hw_open)
	{
		MINI_IGNORE_RESULT(hal_i2c_dev_hw_close(pdev));
	}
	pdev->ctlr = NULL;
	MINI_IGNORE_RESULT(mini_mem_set(&pdev->cfg, 0, sizeof(pdev->cfg)));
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
	if (!pdev || !pdev->ctlr || !pdev->ctlr->i2c)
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
	if (pdev->cfg.addr_width != 0U)
	{
		return MINI_ERR_NOTSUPP;
	}

	mt_err_t ret = i2c_apply_dev_cfg(pdev->ctlr, &pdev->cfg);
	if (ret != MINI_OK)
	{
		return ret;
	}

	pdev->ctlr->hw_inited = true;
	pdev->ctlr->ref_count++;
	pdev->hw_open = 1;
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
	if (!pdev || !pdev->ctlr || !pdev->ctlr->i2c)
	{
		return MINI_ERR_INVAL;
	}
	if (!pdev->hw_open)
	{
		return MINI_OK;
	}

	struct hal_i2c_bus_host *host = pdev->ctlr;
	if (host->ref_count > 0)
	{
		host->ref_count--;
	}
	if (host->ref_count == 0)
	{
		LL_I2C_Disable((I2C_TypeDef *)host->i2c);
		host->hw_inited = false;
	}

	pdev->hw_open = 0;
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
	if (!tx)
	{
		return MINI_ERR_INVAL;
	}
	mt_err_t ret = i2c_prepare(pdev, len);
	if (ret != MINI_OK)
	{
		return ret;
	}
	return i2c_master_write_poll((I2C_TypeDef *)pdev->ctlr->i2c, &pdev->cfg, tx, len,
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
	if (!rx)
	{
		return MINI_ERR_INVAL;
	}
	mt_err_t ret = i2c_prepare(pdev, len);
	if (ret != MINI_OK)
	{
		return ret;
	}
	return i2c_master_read_poll((I2C_TypeDef *)pdev->ctlr->i2c, &pdev->cfg, rx, len,
				    timeout_ms);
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
	if (!tx && !rx)
	{
		return MINI_ERR_INVAL;
	}
	if (tx && !rx)
	{
		return hal_i2c_write(pdev, tx, len, timeout_ms);
	}
	if (!tx && rx)
	{
		return hal_i2c_read(pdev, rx, len, timeout_ms);
	}

	mt_err_t ret = i2c_prepare(pdev, len);
	if (ret != MINI_OK)
	{
		return ret;
	}
	return i2c_master_wtr_poll((I2C_TypeDef *)pdev->ctlr->i2c, &pdev->cfg, tx, rx, len,
				   timeout_ms);
}

static mt_err_t i2c_dma_tx_phase(I2C_TypeDef *i2c, DMA_TypeDef *dma, uint32_t stream,
				 const uint8_t *tx, size_t len, uint32_t start, uint32_t timeout_ms)
{
	f407_dma_disable_wait(dma, stream);
	f407_dma_clear_all_flags(dma, stream);
	LL_DMA_ConfigAddresses(dma, stream, (uint32_t)(uintptr_t)tx, (uint32_t)(uintptr_t)&i2c->DR,
			       LL_DMA_DIRECTION_MEMORY_TO_PERIPH);
	LL_DMA_SetDataLength(dma, stream, (uint32_t)len);

	LL_I2C_EnableDMAReq_TX(i2c);
	LL_DMA_EnableStream(dma, stream);

	mt_err_t ret = MINI_OK;
	while (!f407_dma_is_active_tc(dma, stream))
	{
		ret = i2c_check_bus_errors(i2c, true);
		if (ret != MINI_OK)
		{
			goto cleanup;
		}
		if (f407_dma_is_active_te(dma, stream))
		{
			LL_I2C_GenerateStopCondition(i2c);
			ret = MINI_ERR_IO;
			goto cleanup;
		}
		if (f407_timeout_expired(start, timeout_ms))
		{
			LL_I2C_GenerateStopCondition(i2c);
			ret = MINI_ERR_TIMEOUT;
			goto cleanup;
		}
	}

	ret = i2c_wait_flag(i2c, LL_I2C_IsActiveFlag_BTF, start, timeout_ms);

cleanup:
	LL_I2C_DisableDMAReq_TX(i2c);
	f407_dma_disable_wait(dma, stream);
	f407_dma_clear_all_flags(dma, stream);
	return ret;
}

static mt_err_t i2c_dma_rx_phase(I2C_TypeDef *i2c, DMA_TypeDef *dma, uint32_t stream, uint8_t *rx,
				 size_t len, uint32_t start, uint32_t timeout_ms)
{
	f407_dma_disable_wait(dma, stream);
	f407_dma_clear_all_flags(dma, stream);
	LL_DMA_ConfigAddresses(dma, stream, (uint32_t)(uintptr_t)&i2c->DR, (uint32_t)(uintptr_t)rx,
			       LL_DMA_DIRECTION_PERIPH_TO_MEMORY);
	LL_DMA_SetDataLength(dma, stream, (uint32_t)len);

	LL_I2C_EnableDMAReq_RX(i2c);
	LL_DMA_EnableStream(dma, stream);
	LL_I2C_ClearFlag_ADDR(i2c);

	mt_err_t ret = MINI_OK;
	while (!f407_dma_is_active_tc(dma, stream))
	{
		ret = i2c_check_bus_errors(i2c, true);
		if (ret != MINI_OK)
		{
			goto cleanup;
		}
		if (f407_dma_is_active_te(dma, stream))
		{
			LL_I2C_GenerateStopCondition(i2c);
			ret = MINI_ERR_IO;
			goto cleanup;
		}
		if (f407_timeout_expired(start, timeout_ms))
		{
			LL_I2C_GenerateStopCondition(i2c);
			ret = MINI_ERR_TIMEOUT;
			goto cleanup;
		}
	}

cleanup:
	LL_I2C_DisableDMAReq_RX(i2c);
	LL_I2C_DisableLastDMA(i2c);
	f407_dma_disable_wait(dma, stream);
	f407_dma_clear_all_flags(dma, stream);
	if (ret == MINI_OK)
	{
		LL_I2C_GenerateStopCondition(i2c);
	}
	return ret;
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
	if (!pdev || !tx || !pdev->ctlr || !pdev->ctlr->i2c)
	{
		return MINI_ERR_INVAL;
	}
	if (!pdev->hw_open || !pdev->ctlr->bus_ready)
	{
		return MINI_ERR_NODEV;
	}
	if (pdev->ctlr->cfg.dma_tx.dma_enable == 0U)
	{
		return MINI_ERR_NOTSUPP;
	}

	mt_err_t ret = i2c_prepare(pdev, len);
	if (ret != MINI_OK)
	{
		return ret;
	}

	DMA_TypeDef *dma = (DMA_TypeDef *)pdev->ctlr->cfg.dma_tx.dma_handle;
	I2C_TypeDef *i2c = (I2C_TypeDef *)pdev->ctlr->i2c;
	if (!dma)
	{
		return MINI_ERR_IO;
	}

	uint32_t start = f407_time_ms();
	uint32_t to    = timeout_ms ? timeout_ms : 1000U;
	ret	       = i2c_wait_not_busy(i2c, start, to);
	if (ret != MINI_OK)
	{
		return ret;
	}

	ret = i2c_send_addr(i2c, i2c_addr_byte(&pdev->cfg, false), start, to);
	if (ret != MINI_OK)
	{
		return ret;
	}
	LL_I2C_ClearFlag_ADDR(i2c);

	ret = i2c_dma_tx_phase(i2c, dma, pdev->ctlr->cfg.dma_tx.dma_stream, tx, len, start, to);
	if (ret == MINI_OK)
	{
		LL_I2C_GenerateStopCondition(i2c);
	}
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
	if (!pdev || !rx || !pdev->ctlr || !pdev->ctlr->i2c)
	{
		return MINI_ERR_INVAL;
	}
	if (!pdev->hw_open || !pdev->ctlr->bus_ready)
	{
		return MINI_ERR_NODEV;
	}
	if (pdev->ctlr->cfg.dma_rx.dma_enable == 0U)
	{
		return MINI_ERR_NOTSUPP;
	}

	mt_err_t ret = i2c_prepare(pdev, len);
	if (ret != MINI_OK)
	{
		return ret;
	}

	if (len == 1U)
	{
		return i2c_master_read_poll((I2C_TypeDef *)pdev->ctlr->i2c, &pdev->cfg, rx, len,
					    timeout_ms);
	}

	DMA_TypeDef *dma = (DMA_TypeDef *)pdev->ctlr->cfg.dma_rx.dma_handle;
	I2C_TypeDef *i2c = (I2C_TypeDef *)pdev->ctlr->i2c;
	if (!dma)
	{
		return MINI_ERR_IO;
	}

	uint32_t start = f407_time_ms();
	uint32_t to    = timeout_ms ? timeout_ms : 1000U;
	ret	       = i2c_wait_not_busy(i2c, start, to);
	if (ret != MINI_OK)
	{
		return ret;
	}

	LL_I2C_AcknowledgeNextData(i2c, LL_I2C_ACK);
	LL_I2C_EnableLastDMA(i2c);

	ret = i2c_send_addr(i2c, i2c_addr_byte(&pdev->cfg, true), start, to);
	if (ret != MINI_OK)
	{
		LL_I2C_DisableLastDMA(i2c);
		return ret;
	}

	return i2c_dma_rx_phase(i2c, dma, pdev->ctlr->cfg.dma_rx.dma_stream, rx, len, start, to);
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
	if (!pdev || !tx || !rx || !pdev->ctlr || !pdev->ctlr->i2c)
	{
		return MINI_ERR_INVAL;
	}
	if (!pdev->hw_open || !pdev->ctlr->bus_ready)
	{
		return MINI_ERR_NODEV;
	}
	if (pdev->ctlr->cfg.dma_tx.dma_enable == 0U ||
	    (len > 1U && pdev->ctlr->cfg.dma_rx.dma_enable == 0U))
	{
		return MINI_ERR_NOTSUPP;
	}

	mt_err_t ret = i2c_prepare(pdev, len);
	if (ret != MINI_OK)
	{
		return ret;
	}

	DMA_TypeDef *dma_tx = (DMA_TypeDef *)pdev->ctlr->cfg.dma_tx.dma_handle;
	I2C_TypeDef *i2c    = (I2C_TypeDef *)pdev->ctlr->i2c;
	if (!dma_tx)
	{
		return MINI_ERR_IO;
	}

	uint32_t start = f407_time_ms();
	uint32_t to    = timeout_ms ? timeout_ms : 1000U;
	ret	       = i2c_wait_not_busy(i2c, start, to);
	if (ret != MINI_OK)
	{
		return ret;
	}

	ret = i2c_send_addr(i2c, i2c_addr_byte(&pdev->cfg, false), start, to);
	if (ret != MINI_OK)
	{
		return ret;
	}
	LL_I2C_ClearFlag_ADDR(i2c);

	ret = i2c_dma_tx_phase(i2c, dma_tx, pdev->ctlr->cfg.dma_tx.dma_stream, tx, len, start, to);
	if (ret != MINI_OK)
	{
		return ret;
	}

	if (len == 1U)
	{
		LL_I2C_AcknowledgeNextData(i2c, LL_I2C_NACK);
		ret = i2c_send_addr(i2c, i2c_addr_byte(&pdev->cfg, true), start, to);
		if (ret != MINI_OK)
		{
			return ret;
		}
		return i2c_read_phase(i2c, rx, len, start, to);
	}

	DMA_TypeDef *dma_rx = (DMA_TypeDef *)pdev->ctlr->cfg.dma_rx.dma_handle;
	if (!dma_rx)
	{
		LL_I2C_GenerateStopCondition(i2c);
		return MINI_ERR_IO;
	}

	LL_I2C_AcknowledgeNextData(i2c, LL_I2C_ACK);
	LL_I2C_EnableLastDMA(i2c);

	ret = i2c_send_addr(i2c, i2c_addr_byte(&pdev->cfg, true), start, to);
	if (ret != MINI_OK)
	{
		LL_I2C_DisableLastDMA(i2c);
		return ret;
	}

	return i2c_dma_rx_phase(i2c, dma_rx, pdev->ctlr->cfg.dma_rx.dma_stream, rx, len, start, to);
}

/* ---- 从机模式强实现 (STM32F4 LL_I2C Slave) ---- */

static mt_err_t i2c_slave_wait_addr(I2C_TypeDef *i2c, uint32_t start, uint32_t timeout_ms,
				    bool *is_tx_dir)
{
	LL_I2C_AcknowledgeNextData(i2c, LL_I2C_ACK);
	while (LL_I2C_IsActiveFlag_ADDR(i2c) == 0U)
	{
		mt_err_t err = i2c_check_bus_errors(i2c, false);
		if (err != MINI_OK)
		{
			return err;
		}
		if (f407_timeout_expired(start, timeout_ms))
		{
			return MINI_ERR_TIMEOUT;
		}
	}

	uint32_t dir = LL_I2C_GetTransferDirection(i2c);
	*is_tx_dir   = (dir == LL_I2C_DIRECTION_READ);
	LL_I2C_ClearFlag_ADDR(i2c);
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
	if (!data)
	{
		return MINI_ERR_INVAL;
	}
	mt_err_t ret = i2c_prepare(pdev, len);
	if (ret != MINI_OK)
	{
		return ret;
	}

	I2C_TypeDef *i2c   = (I2C_TypeDef *)pdev->ctlr->i2c;
	uint32_t     start = f407_time_ms();
	uint32_t     to	   = timeout_ms ? timeout_ms : 1000U;
	bool	     is_tx = false;

	ret = i2c_slave_wait_addr(i2c, start, to, &is_tx);
	if (ret != MINI_OK)
	{
		return ret;
	}
	if (!is_tx)
	{
		return MINI_ERR_IO;
	}

	for (size_t i = 0U; i < len; i++)
	{
		while (LL_I2C_IsActiveFlag_TXE(i2c) == 0U)
		{
			if (LL_I2C_IsActiveFlag_AF(i2c) != 0U)
			{
				LL_I2C_ClearFlag_AF(i2c);
				return MINI_OK; /* 主机提前 NACK 结束读事务 */
			}
			if (f407_timeout_expired(start, to))
			{
				return MINI_ERR_TIMEOUT;
			}
		}
		LL_I2C_TransmitData8(i2c, data[i]);
	}

	/* 等待主机发末字节 NACK 结束事务 */
	while (LL_I2C_IsActiveFlag_AF(i2c) == 0U && LL_I2C_IsActiveFlag_STOP(i2c) == 0U)
	{
		if (f407_timeout_expired(start, to))
		{
			return MINI_ERR_TIMEOUT;
		}
	}
	if (LL_I2C_IsActiveFlag_AF(i2c) != 0U)
	{
		LL_I2C_ClearFlag_AF(i2c);
	}
	if (LL_I2C_IsActiveFlag_STOP(i2c) != 0U)
	{
		LL_I2C_ClearFlag_STOP(i2c);
	}
	return MINI_OK;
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
	if (!rx_data || !trans_len)
	{
		return MINI_ERR_INVAL;
	}
	*trans_len = 0U;

	mt_err_t ret = i2c_prepare(pdev, rx_cap);
	if (ret != MINI_OK)
	{
		return ret;
	}

	I2C_TypeDef *i2c   = (I2C_TypeDef *)pdev->ctlr->i2c;
	uint32_t     start = f407_time_ms();
	uint32_t     to	   = timeout_ms ? timeout_ms : 1000U;
	bool	     is_tx = false;

	ret = i2c_slave_wait_addr(i2c, start, to, &is_tx);
	if (ret != MINI_OK)
	{
		return ret;
	}
	if (is_tx)
	{
		return MINI_ERR_IO;
	}

	size_t got = 0U;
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
		if (f407_timeout_expired(start, to))
		{
			return MINI_ERR_TIMEOUT;
		}
	}

	/* 若主机还在发 STOP，清理 STOPF */
	if (LL_I2C_IsActiveFlag_STOP(i2c) != 0U)
	{
		LL_I2C_ClearFlag_STOP(i2c);
	}
	*trans_len = got;
	return MINI_OK;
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
	if (!tx && !rx)
	{
		return MINI_ERR_INVAL;
	}
	mt_err_t ret = i2c_prepare(pdev, len);
	if (ret != MINI_OK)
	{
		return ret;
	}

	I2C_TypeDef *i2c   = (I2C_TypeDef *)pdev->ctlr->i2c;
	uint32_t     start = f407_time_ms();
	uint32_t     to	   = timeout_ms ? timeout_ms : 1000U;
	bool	     is_tx = false;

	ret = i2c_slave_wait_addr(i2c, start, to, &is_tx);
	if (ret != MINI_OK)
	{
		return ret;
	}

	if (is_tx)
	{
		if (!tx)
		{
			return MINI_ERR_INVAL;
		}
		for (size_t i = 0U; i < len; i++)
		{
			while (LL_I2C_IsActiveFlag_TXE(i2c) == 0U)
			{
				if (LL_I2C_IsActiveFlag_AF(i2c) != 0U)
				{
					LL_I2C_ClearFlag_AF(i2c);
					return MINI_OK;
				}
				if (f407_timeout_expired(start, to))
				{
					return MINI_ERR_TIMEOUT;
				}
			}
			LL_I2C_TransmitData8(i2c, tx[i]);
		}
		while (LL_I2C_IsActiveFlag_AF(i2c) == 0U && LL_I2C_IsActiveFlag_STOP(i2c) == 0U)
		{
			if (f407_timeout_expired(start, to))
			{
				return MINI_ERR_TIMEOUT;
			}
		}
		if (LL_I2C_IsActiveFlag_AF(i2c) != 0U)
		{
			LL_I2C_ClearFlag_AF(i2c);
		}
		if (LL_I2C_IsActiveFlag_STOP(i2c) != 0U)
		{
			LL_I2C_ClearFlag_STOP(i2c);
		}
		return MINI_OK;
	}

	if (!rx)
	{
		return MINI_ERR_INVAL;
	}
	size_t got = 0U;
	while (got < len)
	{
		if (LL_I2C_IsActiveFlag_RXNE(i2c) != 0U)
		{
			rx[got++] = LL_I2C_ReceiveData8(i2c);
			continue;
		}
		if (LL_I2C_IsActiveFlag_STOP(i2c) != 0U)
		{
			LL_I2C_ClearFlag_STOP(i2c);
			break;
		}
		if (f407_timeout_expired(start, to))
		{
			return MINI_ERR_TIMEOUT;
		}
	}
	if (LL_I2C_IsActiveFlag_STOP(i2c) != 0U)
	{
		LL_I2C_ClearFlag_STOP(i2c);
	}
	return MINI_OK;
}
