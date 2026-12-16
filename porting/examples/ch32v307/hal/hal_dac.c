/**
 * @file hal_dac.c
 * @brief CH32V307 DAC HAL (基于 WCH SPL ch32v30x_dac / ch32v30x_dma / ch32v30x_gpio)
 * @note  CH32V307 移植要点:
 *        - 时钟/引脚/通道/触发/对齐/输出缓冲均由 DTS 直投, 不做硬编码默认引脚或通道兜底
 *        - DMA 通道与 AHB 时钟映射统一走 ch32_hal_dma.h; 写入按 R12B/L12B/R8B 选对应 DHR
 *
 * +---------------------------------------------------------------------------------------------------+
 * | VFS (vfs-dac.c) DTS -> HAL 字段映射                                                               |
 * +------+-----------------------------------------+--------------------------------------------------+
 * | 级别 | DTS 属性                                | HAL 配置字段                                     |
 * +------+-----------------------------------------+--------------------------------------------------+
 * | 必选 | dac-base / dac-clk                      | host->dac_handle / config.dac_clk_periph         |
 * | 必选 | channel / trigger-source                | config.{channel,trigger_source}                  |
 * | 可选 | data-align / output-buf / dma-enable    | config.{data_align,output_buf,dma_enable}        |
 * | 可选 | it-enable / sw-trigger / dma-data-align | config.{it_enable,dac_sw_trigger,dma_data_align} |
 * | 可选 | wave-auto-generation-{mode,config}      | config.wave_auto_generation_*                    |
 * | 可选 | gpio-pin[8]                             | host->gpio_cfg.*                                 |
 * | 可选 | dma-cfg[...] + dma-*                    | host->dma_cfg.*                                  |
 * +------+-----------------------------------------+--------------------------------------------------+
 */

#include "hal_dac.h"

#include "ch32_hal_dma.h"
#include "ch32v30x_dac.h"
#include "ch32v30x_gpio.h"
#include "ch32v30x_rcc.h"
#include "status.h"

/* 按通道与对齐方式返回 DAC 数据保持寄存器 (DHR) 地址 */
static uintptr_t dac_dhr_addr(uint32_t ch, uint32_t align)
{
	if (ch == DAC_Channel_2)
	{
		if (align == DAC_Align_12b_L)
			return (uintptr_t)&DAC->L12BDHR2;
		if (align == DAC_Align_8b_R)
			return (uintptr_t)&DAC->R8BDHR2;
		return (uintptr_t)&DAC->R12BDHR2;
	}

	if (align == DAC_Align_12b_L)
		return (uintptr_t)&DAC->L12BDHR1;
	if (align == DAC_Align_8b_R)
		return (uintptr_t)&DAC->R8BDHR1;
	return (uintptr_t)&DAC->R12BDHR1;
}

/**
 * @brief 绑定 DAC 设备对象与主机/平台配置 (probe 阶段最先调用)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL、host_cfg==NULL 或 unique_cfg==NULL 返回 MINI_ERR_INVAL; 绑定 pdev->host 与 pdev->unique。
 *        - 不应做: 不得在此使能 DAC 输出引脚或开启转换 (硬件初始化在随后的 hal_dac_init 完成)。
 */
mt_err_t hal_dac_device_init(hal_dac_device *pdev, hal_dac_host_config *host_cfg,
			     hal_dac_platform_unique_config *unique_cfg)
{
	if ((pdev == NULL) || (host_cfg == NULL) || (unique_cfg == NULL))
		return MINI_ERR_INVAL;

	if (pdev->host != NULL)
		(void)hal_dac_force_stop(pdev);

	pdev->host   = host_cfg;
	pdev->unique = unique_cfg;
	return MINI_OK;
}

/**
 * @brief 关闭并解绑 DAC 设备 (remove/probe 失败回滚时调用)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 确保通道与时钟/DMA 已关闭, 解绑 pdev->host=NULL。
 *        - 不应做: 不得在未停止 DMA 的情况下直接释放总线或引脚。
 */
mt_err_t hal_dac_close(hal_dac_device *pdev)
{
	mt_err_t ret;

	if (pdev == NULL)
		return MINI_ERR_INVAL;

	if (pdev->host != NULL)
	{
		ret = hal_dac_force_stop(pdev);
		if (ret != MINI_OK)
			return ret;
	}

	pdev->host   = NULL;
	pdev->unique = NULL;
	return MINI_OK;
}

/**
 * @brief 初始化 DAC 硬件控制器、模拟引脚与触发/DMA 模式 (probe 阶段调用)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 或 pdev->host==NULL 返回 MINI_ERR_INVAL; 开启 DAC 与 GPIO 时钟、将输出脚设为模拟态, 配置通道参数。
 *        - 不应做: 不得在 init 中直接开启输出或触发 DMA 波形 (由 vfs_dac_open 调 hal_dac_start 启动)。
 */
mt_err_t hal_dac_init(hal_dac_device *pdev)
{
	hal_dac_host_config *host;
	GPIO_InitTypeDef     gpio_init;
	DAC_InitTypeDef	     dac_init;

	if ((pdev == NULL) || (pdev->host == NULL))
		return MINI_ERR_INVAL;

	host = pdev->host;
	if (host->config.dac_clk_periph != 0U)
		RCC_APB1PeriphClockCmd(host->config.dac_clk_periph, ENABLE);
	(void)hal_dac_force_stop(pdev);

	if ((host->gpio_cfg.port != 0U) && (host->gpio_cfg.pin != 0U))
	{
		if (host->gpio_cfg.clk_bus != 0U)
			RCC_APB2PeriphClockCmd(host->gpio_cfg.clk_bus, ENABLE);

		GPIO_StructInit(&gpio_init);
		gpio_init.GPIO_Pin  = host->gpio_cfg.pin;
		gpio_init.GPIO_Mode = GPIO_Mode_AIN;
		GPIO_Init((GPIO_TypeDef *)host->gpio_cfg.port, &gpio_init);
	}

	DAC_StructInit(&dac_init);
	dac_init.DAC_Trigger			  = host->config.trigger_source;
	dac_init.DAC_WaveGeneration		  = host->config.wave_auto_generation_mode;
	dac_init.DAC_LFSRUnmask_TriangleAmplitude = host->config.wave_auto_generation_config;
	dac_init.DAC_OutputBuffer		  = host->config.output_buf;
	DAC_Init(host->config.channel, &dac_init);

	return MINI_OK;
}

/**
 * @brief 启动 DAC 输出 (首次 open 或 ioctl 启动时调用)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 使能 DAC 通道 (若配置了 DMA 波形模式则同步启动 DMA/触发器)。
 *        - 不应做: 不得覆盖用户此前通过 set_value 写入的输出码值 (除非硬件复位态)。
 */
mt_err_t hal_dac_start(hal_dac_device *pdev)
{
	const hal_dac_host_config *host;

	if ((pdev == NULL) || (pdev->host == NULL))
		return MINI_ERR_INVAL;

	host = pdev->host;
	DAC_Cmd(host->config.channel, ENABLE);

	if ((host->config.dma_enable != 0U) && (host->dma_cfg.dma_handle != 0U))
	{
		DMA_Channel_TypeDef *chan =
			ch32_dma_channel(host->dma_cfg.dma_handle, host->dma_cfg.dma_stream);
		if (chan == NULL)
			return MINI_ERR_INVAL;
		DAC_DMACmd(host->config.channel, ENABLE);
		DMA_Cmd(chan, ENABLE);
	}

	return MINI_OK;
}

/**
 * @brief 暂停 DAC DMA 波形输出 (不销毁配置)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 暂停 DMA 传输或外部触发源, 维持当前输出电平。
 *        - 不应做: 不得彻底反初始化 DAC 外设 (后续会通过 hal_dac_resume 恢复)。
 */
mt_err_t hal_dac_dma_pause(hal_dac_device *pdev)
{
	const hal_dac_host_config *host;
	DMA_Channel_TypeDef	  *chan;

	if ((pdev == NULL) || (pdev->host == NULL))
		return MINI_ERR_INVAL;

	host = pdev->host;
	if ((host->config.dma_enable == 0U) || (host->dma_cfg.dma_handle == 0U))
		return MINI_ERR_NOTSUPP;

	chan = ch32_dma_channel(host->dma_cfg.dma_handle, host->dma_cfg.dma_stream);
	if (chan == NULL)
		return MINI_ERR_INVAL;

	DAC_DMACmd(host->config.channel, DISABLE);
	DMA_Cmd(chan, DISABLE);
	return MINI_OK;
}

/**
 * @brief 暂停 DAC 基础输出 (非 DMA 模式)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 暂停通道输出或触发。
 *        - 不应做: 不得破坏通道基础配置, 以便 hal_dac_resume 恢复。
 */
mt_err_t hal_dac_base_pause(hal_dac_device *pdev)
{
	if ((pdev == NULL) || (pdev->host == NULL))
		return MINI_ERR_INVAL;

	DAC_Cmd(pdev->host->config.channel, DISABLE);
	return MINI_OK;
}

/**
 * @brief 电源管理挂起 DAC (vfs suspend 钩子调用)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 挂起当前运行的 DAC/DMA 通道。
 *        - 不应做: 不得丢失 pdev->host 配置缓存。
 */
mt_err_t hal_dac_pause(hal_dac_device *pdev)
{
	if ((pdev == NULL) || (pdev->host == NULL))
		return MINI_ERR_INVAL;

	if (pdev->host->config.dma_enable != 0U)
		return hal_dac_dma_pause(pdev);
	return hal_dac_base_pause(pdev);
}

/**
 * @brief 恢复 DAC 输出 (suspend 恢复或 ioctl 恢复时调用)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 恢复被 pause 的通道或 DMA 输出。
 *        - 不应做: 不得重置已有配置为默认值。
 */
mt_err_t hal_dac_resume(hal_dac_device *pdev)
{
	return hal_dac_start(pdev);
}

/**
 * @brief 设置 DAC 输出码值 (VFS 已完成位宽缩放、偏移校准与满量程钳位)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 将硬件域码值 value 直接写入数据保持寄存器 (如 DHR) 并触发更新。
 *        - 不应做: 不得在 HAL 内重复做位宽缩放或软件偏移校准 (上层 vfs-dac 已完成)。
 */
mt_err_t hal_dac_set_value(hal_dac_device *pdev, uint32_t value)
{
	const hal_dac_config *cfg;

	if ((pdev == NULL) || (pdev->host == NULL))
		return MINI_ERR_INVAL;

	cfg = &pdev->host->config;
	if (cfg->channel == DAC_Channel_2)
		DAC_SetChannel2Data(cfg->data_align, (uint16_t)value);
	else
		DAC_SetChannel1Data(cfg->data_align, (uint16_t)value);

	/* 仅软件触发模式需拉 SWTR 推进 DHR->DOR; 硬件触发/无触发由硬件自动装载 */
	if (cfg->trigger_source == DAC_Trigger_Software)
		DAC_SoftwareTriggerCmd(cfg->channel, ENABLE);

	return MINI_OK;
}

/**
 * @brief 读取 DAC 当前输出码值
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 或 value==NULL 返回 MINI_ERR_INVAL; 从硬件数据输出寄存器 (DOR) 读取当前实际输出值。
 *        - 不应做: 不得仅返回软件缓存值而忽略硬件当前状态。
 */
mt_err_t hal_dac_get_value(hal_dac_device *pdev, uint32_t *value)
{
	if ((pdev == NULL) || (pdev->host == NULL) || (value == NULL))
		return MINI_ERR_INVAL;

	*value = (uint32_t)DAC_GetDataOutputValue(pdev->host->config.channel);
	return MINI_OK;
}

/**
 * @brief 获取 DAC DMA 剩余传输计数
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 或 remaining==NULL 返回 MINI_ERR_INVAL; 读取 DMA 剩余项数。未支持 DMA 返回 MINI_ERR_NOTSUPP。
 *        - 不应做: 不得在查询过程中停止或重启 DMA。
 */
mt_err_t hal_dac_get_dma_progress(hal_dac_device *pdev, uint32_t *remaining)
{
	const hal_dac_host_config *host;
	DMA_Channel_TypeDef	  *chan;

	if ((pdev == NULL) || (pdev->host == NULL) || (remaining == NULL))
		return MINI_ERR_INVAL;

	host = pdev->host;
	if ((host->config.dma_enable == 0U) || (host->dma_cfg.dma_handle == 0U))
		return MINI_ERR_NOTSUPP;

	chan = ch32_dma_channel(host->dma_cfg.dma_handle, host->dma_cfg.dma_stream);
	if (chan == NULL)
		return MINI_ERR_INVAL;

	*remaining = (uint32_t)DMA_GetCurrDataCounter(chan);
	return MINI_OK;
}

/**
 * @brief 写入 DAC DMA 波形缓冲区并更新传输长度
 * @note  平台内部约定:
 *        - 应做: pdev==NULL、data==NULL 或 len==0 返回 MINI_ERR_INVAL; 配置 DMA 源地址与长度 (必要时先停再配后启)。
 *        - 不应做: 不得在内部额外分配堆内存拷贝波形数据 (调用者保证缓冲区生命周期)。
 */
mt_err_t hal_dac_write_dma_buffer(hal_dac_device *pdev, const uint16_t *data, uint32_t len)
{
	const hal_dac_host_config *host;
	DMA_Channel_TypeDef	  *chan;
	DMA_InitTypeDef		   dma_init;
	uint32_t		   dma_clk;
	uint32_t		   align;

	if ((pdev == NULL) || (pdev->host == NULL) || (data == NULL) || (len == 0U) ||
	    (len > 0xFFFFU))
		return MINI_ERR_INVAL;

	host = pdev->host;
	if ((host->config.dma_enable == 0U) || (host->dma_cfg.dma_handle == 0U))
		return MINI_ERR_NOTSUPP;

	chan = ch32_dma_channel(host->dma_cfg.dma_handle, host->dma_cfg.dma_stream);
	if (chan == NULL)
		return MINI_ERR_INVAL;

	dma_clk = ch32_dma_rcc(host->dma_cfg.dma_handle);
	if (dma_clk != 0U)
		RCC_AHBPeriphClockCmd(dma_clk, ENABLE);

	align = (host->config.dma_data_align != 0U) ? host->config.dma_data_align
						    : host->config.data_align;

	/* 先关 DAC DMA 请求再停通道, 防止重配期间误触发搬运 */
	DAC_DMACmd(host->config.channel, DISABLE);
	DMA_Cmd(chan, DISABLE);
	DMA_DeInit(chan);

	DMA_StructInit(&dma_init);
	dma_init.DMA_PeripheralBaseAddr = (uint32_t)dac_dhr_addr(host->config.channel, align);
	dma_init.DMA_MemoryBaseAddr	= (uint32_t)(uintptr_t)data;
	dma_init.DMA_DIR		= (host->dma_cfg.dma_direction != 0U)
						  ? host->dma_cfg.dma_direction
						  : DMA_DIR_PeripheralDST;
	dma_init.DMA_BufferSize		= len;
	dma_init.DMA_PeripheralInc	= DMA_PeripheralInc_Disable;
	dma_init.DMA_MemoryInc		= DMA_MemoryInc_Enable;
	dma_init.DMA_PeripheralDataSize = (host->dma_cfg.dma_periph_data_size != 0U)
						  ? host->dma_cfg.dma_periph_data_size
						  : DMA_PeripheralDataSize_HalfWord;
	dma_init.DMA_MemoryDataSize = (host->dma_cfg.dma_data_size != 0U)
					      ? host->dma_cfg.dma_data_size
					      : DMA_MemoryDataSize_HalfWord;
	dma_init.DMA_Mode =
		(host->dma_cfg.dma_mode != 0U) ? host->dma_cfg.dma_mode : DMA_Mode_Circular;
	dma_init.DMA_Priority = host->dma_cfg.dma_priority;
	dma_init.DMA_M2M      = DMA_M2M_Disable;
	DMA_Init(chan, &dma_init);

	DAC_DMACmd(host->config.channel, ENABLE);
	DMA_Cmd(chan, ENABLE);
	return (mt_err_t)len;
}

/**
 * @brief 停止 DAC DMA 传输
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 关闭 DAC DMA 请求与对应 DMA 流。
 *        - 不应做: 不得直接清空 host 配置指针。
 */
mt_err_t hal_dac_stop_dma(hal_dac_device *pdev)
{
	const hal_dac_host_config *host;
	DMA_Channel_TypeDef	  *chan;

	if ((pdev == NULL) || (pdev->host == NULL))
		return MINI_ERR_INVAL;

	host = pdev->host;
	if ((host->config.dma_enable == 0U) || (host->dma_cfg.dma_handle == 0U))
		return MINI_ERR_AGAIN;

	chan = ch32_dma_channel(host->dma_cfg.dma_handle, host->dma_cfg.dma_stream);
	if (chan == NULL)
		return MINI_ERR_INVAL;

	/* 先关 DAC DMA 请求再停通道, 防止重配期间误触发搬运 */
	DAC_DMACmd(host->config.channel, DISABLE);
	DMA_Cmd(chan, DISABLE);
	DMA_DeInit(chan);
	return MINI_OK;
}

/**
 * @brief 停止 DAC 基础通道输出
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 关闭 DAC 通道使能。
 *        - 不应做: 不得影响同控制器上其它独立 DAC 通道。
 */
mt_err_t hal_dac_base_stop(hal_dac_device *pdev)
{
	if ((pdev == NULL) || (pdev->host == NULL))
		return MINI_ERR_INVAL;

	DAC_Cmd(pdev->host->config.channel, DISABLE);
	return MINI_OK;
}

/**
 * @brief 强制停止 DAC 输出 (末次 close、remove 及安全停机路径调用)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 立即停止 DMA (若运行) 并关闭 DAC 通道输出使能。
 *        - 不应做: 不得阻塞等待 DMA 周期自然结束, 也不得释放 pdev->host (后续 close/re-open 可能复用)。
 */
mt_err_t hal_dac_force_stop(hal_dac_device *pdev)
{
	if ((pdev == NULL) || (pdev->host == NULL))
		return MINI_ERR_INVAL;

	if (pdev->host->config.dma_enable != 0U)
		MINI_IGNORE_RESULT(hal_dac_stop_dma(pdev));

	return hal_dac_base_stop(pdev);
}
