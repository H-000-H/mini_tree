/**
 * @file hal_adc.c
 * @author H-000-H
 * @brief hal adc 实现
 * @note Weak empty HAL stub — board overrides.
 *       移植时直接复制本文件为板级强实现, 按各函数 Doxygen @note 平台内部约定实现。
 * @copyright SPDX-License-Identifier: Apache-2.0
 
 *
 * +---------------------------------------------------------------------------------------------------------+
 * | VFS (vfs-adc.c) DTS -> HAL 字段映射                                                                     |
 * +--------+------------------------------------------+-----------------------------------------------------+
 * | 级别   | DTS 属性                                 | HAL 配置字段                                        |
 * +--------+------------------------------------------+-----------------------------------------------------+
 * | 必选   | adc-base / adc-clk-bus                   | host->adc_handle / config.adc_clk_bus               |
 * | 必选   | channel-num / resolution / align         | config.{channel_num,resolution,align}               |
 * | 必选   | sequencer-mode / continuous-mode         | config.{sequencer_mode,continuous_mode}             |
 * | 必选   | trigger-src / sequencer-{length,discont} | config.{trigger_src,SequencerLength,Discont}        |
 * | 必选   | eoc-flag / dma-mode / output-buf         | config.{EOC_flag,dma_mode,output_buf}               |
 * | 可选   | internal-ch-{enable,select} / sw-trigger | config.{internal_ch_*,sw_trigger}                   |
 * | 可选   | dma-reg-mode                             | config.dma_reg_mode                                 |
 * | 可选   | gpio-pin[8]                              | host->gpio_cfg.*                                    |
 * | 可选   | multi-cfg[4]                             | host->multi_cfg.*                                   |
 * | 可选   | dma-cfg[16]                              | host->dma_cfg.*                                     |
 * | 子节点 | channels[*]                              | host->channels[i].{channel_id,rank,sample_time,...} |
 * +--------+------------------------------------------+-----------------------------------------------------+
 */

#include "hal_adc.h"

#include "compiler_compat.h"
#include "status.h"

#if defined(ESP_PLATFORM)
/* ESP-IDF 构建: 本文件编译为空 — hal_* 由板级组件 (如 hal_esp32s3) 提供 strong
 * 实现, 缺失直接链接报错, 杜绝静默 MINI_ERR_NOTSUPP。非 ESP 构建保留 weak stub 兜底。 */
#else
/**
 * @brief 绑定 ADC 设备与平台配置/主机配置 (vfs_adc probe 最先调用)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL、unique_cfg==NULL 或 host==NULL 返回 MINI_ERR_INVAL; 绑定 pdev->host 与 pdev->unique。
 *        - 不应做: 不得在此操作 ADC 硬件寄存器或开启转换 (硬件初始化由紧随其后的 hal_adc_init 负责)。
 */
MINI_WEAK mt_err_t hal_adc_device_init(hal_adc_device		      *pdev,
				       hal_adc_platform_unique_config *unique_cfg,
				       hal_adc_host_config	      *host)
{
	(void)pdev;
	(void)unique_cfg;
	(void)host;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 解绑 ADC 设备 (vfs_adc remove/probe 失败回滚时调用)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 置 pdev->host=NULL。
 *        - 不应做: 不得在未停止转换或 DMA 的情况下直接释放总线句柄。
 */
MINI_WEAK mt_err_t hal_adc_device_deinit(hal_adc_device *pdev)
{
	(void)pdev;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 初始化 ADC 硬件控制器与通道序列 (vfs_adc probe 阶段调用)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL、pdev->host==NULL 或 host->adc_handle==0 返回 MINI_ERR_INVAL;
 *          开启 ADC 时钟、配置模拟引脚与分辨率/采样时间/扫描序列, 使能 ADC 外设 (如 ADEN)。
 *        - 不应做: 不得在 init 中直接启动转换 (转换由 open/start 触发)。
 */
MINI_WEAK mt_err_t hal_adc_init(hal_adc_device *pdev)
{
	(void)pdev;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 关闭整个 ADC 控制器 (末次 close 与 remove 时调用)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 停止进行中的转换并关闭 ADC 使能位 (如清 ADEN)。
 *        - 不应做: 不得清空 pdev->host 指针 (close 后若再次 open 仍需使用原绑定)。
 */
MINI_WEAK mt_err_t hal_adc_deinit_all_adcx(hal_adc_device *pdev)
{
	(void)pdev;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 移除并反初始化单个 ADC 通道
 * @note  平台内部约定:
 *        - 应做: 从通道配置表移除目标通道、递减通道计数, 并同步更新硬件扫描序列长度寄存器 (如 SQR1)。
 *        - 不应做: 不得在移除单通道时关闭整个 ADC 控制器或破坏剩余通道的顺序。
 */
MINI_WEAK mt_err_t hal_adc_deinit_adcx_channel(hal_adc_device *pdev, uint32_t channel_id)
{
	(void)pdev;
	(void)channel_id;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 启动 ADC 转换 (轮询/单次/连续模式)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 置位启动转换 (如 ADSTART)。
 *        - 不应做: 不得在 start 内部死等转换结束 (等待由 poll_for_conversion 负责)。
 */
MINI_WEAK mt_err_t hal_adc_start(hal_adc_device *pdev)
{
	(void)pdev;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 停止 ADC 转换
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 停止当前转换序列。
 *        - 不应做: 不得销毁通道序列配置或解绑 host。
 */
MINI_WEAK mt_err_t hal_adc_stop(hal_adc_device *pdev)
{
	(void)pdev;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 读取指定通道序号的转换结果
 * @note  平台内部约定:
 *        - 应做: pdev==NULL、out_val==NULL 或 channel_num 超出当前通道数返回 MINI_ERR_INVAL; 回传转换码值。
 *        - 不应做: 不得越界访问通道数组或返回未对齐的垃圾数据。
 */
MINI_WEAK mt_err_t hal_adc_read_value(hal_adc_device *pdev, uint32_t channel_num, uint16_t *out_val)
{
	(void)pdev;
	(void)channel_num;
	(void)out_val;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 轮询等待转换完成并回传状态
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 或 out_status==NULL 返回 MINI_ERR_INVAL; 转换就绪后将非零状态写入 *out_status。
 *        - 不应做: 不得在未就绪时返回 *out_status=0 却上报误导性的错误状态。
 */
MINI_WEAK mt_err_t hal_adc_poll_for_conversion(hal_adc_device *pdev, uint32_t *out_status)
{
	(void)pdev;
	(void)out_status;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 获取当前有效通道数量
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 或 count==NULL 返回 MINI_ERR_INVAL; 回传当前活跃通道数。
 *        - 不应做: 不得修改硬件寄存器或通道配置。
 */
MINI_WEAK mt_err_t hal_adc_get_channel_count(hal_adc_device *pdev, uint32_t *count)
{
	(void)pdev;
	(void)count;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 获取指定序号的通道 ID
 * @note  平台内部约定:
 *        - 应做: pdev==NULL、channel_id==NULL、index<0 或 index>=channel_count 返回 MINI_ERR_INVAL; 回传对应通道 ID。
 *        - 不应做: 不得跳过负数与上界检查。
 */
MINI_WEAK mt_err_t hal_adc_get_channel_id(hal_adc_device *pdev, int index, uint32_t *channel_id)
{
	(void)pdev;
	(void)index;
	(void)channel_id;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 获取指定序号的采样时间配置
 * @note  平台内部约定:
 *        - 应做: pdev==NULL、sample_time==NULL、index<0 或 index>=channel_count 返回 MINI_ERR_INVAL; 回传采样时间宏值。
 *        - 不应做: 不得跳过负数与上界检查。
 */
MINI_WEAK mt_err_t hal_adc_get_channel_sample_time(hal_adc_device *pdev, int index,
						   uint32_t *sample_time)
{
	(void)pdev;
	(void)index;
	(void)sample_time;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 启动 ADC DMA 转换
 * @note  平台内部约定:
 *        - 应做: 支持 DMA 时启动传输; 未实现时必须返回 MINI_ERR_NOTSUPP。
 *        - 不应做: 未实现时不得返回 MINI_OK 假成功。
 */
MINI_WEAK mt_err_t hal_adc_dma_start(hal_adc_device *pdev)
{
	(void)pdev;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 启动带中断的 ADC DMA 转换
 * @note  平台内部约定:
 *        - 应做: 支持 DMA 中断时启动传输; 未实现时必须返回 MINI_ERR_NOTSUPP。
 *        - 不应做: 未实现时不得返回 MINI_OK 假成功。
 */
MINI_WEAK mt_err_t hal_adc_dma_it_start(hal_adc_device *pdev)
{
	(void)pdev;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 读取 DMA 中断模式的 ADC 值
 * @note  平台内部约定:
 *        - 应做: 支持 DMA 中断模式时读取结果; 未实现时必须返回 MINI_ERR_NOTSUPP。
 *        - 不应做: 不得在未实现时写入未初始化数据。
 */
MINI_WEAK mt_err_t hal_adc_dma_it_read_value(hal_adc_device *pdev, uint16_t *out_val)
{
	(void)pdev;
	(void)out_val;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 读取 DMA 模式的 ADC 值
 * @note  平台内部约定:
 *        - 应做: 支持 DMA 模式时读取结果; 未实现时必须返回 MINI_ERR_NOTSUPP。
 *        - 不应做: 不得在未实现时写入未初始化数据。
 */
MINI_WEAK mt_err_t hal_adc_dma_read_value(hal_adc_device *pdev, uint16_t *out_val)
{
	(void)pdev;
	(void)out_val;
	return MINI_ERR_NOTSUPP;
}
#endif /* ESP_PLATFORM */
