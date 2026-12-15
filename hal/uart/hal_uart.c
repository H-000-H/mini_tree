/**
 * @file hal_uart.c
 * @author H-000-H
 * @brief hal uart 实现
 * @note Weak empty HAL stub — board overrides.
 *       移植时直接复制本文件为板级强实现, 按各函数 Doxygen @note 平台内部约定实现。
 * @copyright SPDX-License-Identifier: Apache-2.0
 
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

#include "compiler_compat.h"
#include "status.h"

#if defined(ESP_PLATFORM)
/* ESP-IDF 构建: 本文件编译为空 — hal_* 由板级组件 (如 hal_esp32s3) 提供 strong
 * 实现, 缺失直接链接报错, 杜绝静默 MINI_ERR_NOTSUPP。非 ESP 构建保留 weak stub 兜底。 */
#else
/**
 * @brief 初始化 UART 主机对象 (uart_bus_host_init 调用, 仅校验与缓存)
 * @note  平台内部约定:
 *        - 应做: host==NULL、cfg==NULL 或 cfg->baud_rate==0 返回 MINI_ERR_INVAL; 缓存 host->uart 与 host->cfg, 置 host->hw_inited=false;
 *          支持重复调用以覆盖恢复配置。
 *        - 不应做: 不得在此配置 GPIO 或使能外设控制器 (硬件初始化推迟到 hal_uart_dev_hw_open)。
 */
MINI_WEAK mt_err_t hal_uart_dev_init(struct hal_uart_bus_host	  *host,
				     const struct hal_uart_config *cfg)
{
	(void)host;
	(void)cfg;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 打开 UART 硬件控制器 (uart_bus 打开时调用)
 * @note  平台内部约定:
 *        - 应做: host==NULL 返回 MINI_ERR_INVAL; 开启外设与引脚时钟、配置 TX/RX 复用、波特率与帧格式并使能控制器 (UE/TE/RE),
 *          置 host->hw_inited=true; 须支持 hw_close 后再次 hw_open 且多路 UART 互不串扰。
 *        - 不应做: 不得在内部额外分配堆内存或覆盖 host->cfg 静态配置。
 */
MINI_WEAK mt_err_t hal_uart_dev_hw_open(struct hal_uart_bus_host *host)
{
	(void)host;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 关闭 UART 硬件控制器
 * @note  平台内部约定:
 *        - 应做: host==NULL 返回 MINI_ERR_INVAL; 关闭控制器使能位 (如清 CR1) 并置 host->hw_inited=false。
 *        - 不应做: 不得清空 host->cfg 配置快照 (后续重开需复用)。
 */
MINI_WEAK mt_err_t hal_uart_dev_hw_close(struct hal_uart_bus_host *host)
{
	(void)host;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 同步发送数据 (uart_bus 可能会传栈上临时构造的 hal_uart_dev)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 或 pdev->ctlr==NULL 返回 MINI_ERR_INVAL; len==0 直接返回 MINI_OK; len>0 且 data==NULL 返回 MINI_ERR_INVAL。
 *        - 不应做: 不得长期缓存 pdev 指针 (上层可能传临时栈对象), 应通过 pdev->ctlr 访问主机状态。
 */
MINI_WEAK mt_err_t hal_uart_write(struct hal_uart_dev *pdev, const uint8_t *data, size_t len,
				  uint32_t timeout_ms)
{
	(void)pdev;
	(void)data;
	(void)len;
	(void)timeout_ms;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 同步接收数据 (uart_bus 可能会传栈上临时构造的 hal_uart_dev)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 或 pdev->ctlr==NULL 返回 MINI_ERR_INVAL; len==0 直接返回 MINI_OK; len>0 且 data==NULL 返回 MINI_ERR_INVAL;
 *          在 timeout_ms 内未收满返回 MINI_ERR_TIMEOUT。
 *        - 不应做: 不得长期缓存 pdev 指针, 也不得在无数据时永久死等忽略 timeout_ms。
 */
MINI_WEAK mt_err_t hal_uart_read(struct hal_uart_dev *pdev, uint8_t *data, size_t len,
				 uint32_t timeout_ms)
{
	(void)pdev;
	(void)data;
	(void)len;
	(void)timeout_ms;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief DMA 发送数据
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 支持 DMA 时发起传输, 未实现时必须返回 MINI_ERR_NOTSUPP (供上层自动回退到同步路径)。
 *        - 不应做: 未实现时不得返回 MINI_ERR_IO 或静默假成功。
 */
MINI_WEAK mt_err_t hal_uart_write_dma(struct hal_uart_dev *pdev, const uint8_t *data, size_t len,
				      uint32_t timeout_ms)
{
	(void)pdev;
	(void)data;
	(void)len;
	(void)timeout_ms;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 中止 DMA 传输
 * @note  平台内部约定:
 *        - 应做: 支持 DMA 时立即停止流并清理状态; 未实现时必须返回 MINI_ERR_NOTSUPP。
 *        - 不应做: 不得阻塞等待剩余数据发完。
 */
MINI_WEAK mt_err_t hal_uart_dma_abort(struct hal_uart_dev *pdev)
{
	(void)pdev;
	return MINI_ERR_NOTSUPP;
}
#endif /* ESP_PLATFORM */
