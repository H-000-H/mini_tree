/**
 * @file hal_i2c.c
 * @author H-000-H
 * @brief hal i2c 实现
 * @note Weak empty HAL stub — board overrides.
 *       移植时直接复制本文件为板级强实现, 按各函数 Doxygen @note 平台内部约定实现。
 * @copyright SPDX-License-Identifier: Apache-2.0
 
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

#include "compiler_compat.h"
#include "status.h"

#if defined(ESP_PLATFORM)
/* ESP-IDF 构建: 本文件编译为空 — hal_* 由板级组件 (如 hal_esp32s3) 提供 strong
 * 实现, 缺失直接链接报错, 杜绝静默 MINI_ERR_NOTSUPP。非 ESP 构建保留 weak stub 兜底。 */
#else
/**
 * @brief 初始化 I2C 总线主机对象 (i2c_bus_host_init 调用, 仅绑定与缓存)
 * @note  平台内部约定:
 *        - 应做: host==NULL 或 cfg==NULL 返回 MINI_ERR_INVAL; 缓存 host->i2c 与引脚/总线配置, 支持重复调用恢复。
 *        - 不应做: 不得在此使能外设 PE 位或发起总线信号 (硬件打开在 dev_hw_open 完成)。
 */
MINI_WEAK mt_err_t hal_i2c_bus_host_init(struct hal_i2c_bus_host *host, int hw_idx,
					 const struct hal_i2c_bus_config *cfg)
{
	(void)host;
	(void)hw_idx;
	(void)cfg;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 反初始化 I2C 总线主机对象
 * @note  平台内部约定:
 *        - 应做: host==NULL 返回 MINI_ERR_INVAL; 关闭外设使能位 (如清 PE) 与控制器时钟。
 *        - 不应做: 不得在总线仍有未释放状态时跳过关闭操作。
 */
MINI_WEAK mt_err_t hal_i2c_bus_host_deinit(struct hal_i2c_bus_host *host)
{
	(void)host;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 打开 I2C 设备硬件
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 配置 SCL/SDA 开漏复用与上拉、设置通信速率并使能外设 (如 PE=1)。
 *        - 不应做: 不得将 SCL/SDA 配置为推挽输出 (I2C 必须开漏以防总线冲突)。
 */
MINI_WEAK mt_err_t hal_i2c_dev_hw_open(struct hal_i2c_dev *pdev)
{
	(void)pdev;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 关闭 I2C 设备硬件
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 停止进行中的传输并维护设备关闭状态。
 *        - 不应做: 若同一总线上仍有其它从设备客户端在线, 不得直接断电整个控制器。
 */
MINI_WEAK mt_err_t hal_i2c_dev_hw_close(struct hal_i2c_dev *pdev)
{
	(void)pdev;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 初始化并绑定 I2C 从设备对象到总线主机
 * @note  平台内部约定:
 *        - 应做: pdev==NULL、host==NULL 或 dev_cfg==NULL 返回 MINI_ERR_INVAL; 绑定 pdev->ctlr=host 与从机地址配置。
 *        - 不应做: 不得在此发起任何 I2C 总线起始信号。
 */
MINI_WEAK mt_err_t hal_i2c_dev_init(struct hal_i2c_dev *pdev, struct hal_i2c_bus_host *host,
				    const struct hal_i2c_device_config *dev_cfg)
{
	(void)pdev;
	(void)host;
	(void)dev_cfg;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 反初始化 I2C 从设备对象
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 清理设备绑定状态。
 *        - 不应做: 不得影响同总线上其它已注册从设备。
 */
MINI_WEAK mt_err_t hal_i2c_dev_deinit(struct hal_i2c_dev *pdev)
{
	(void)pdev;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief I2C 同步先写后读 (Repeated Start)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL、tx==NULL、rx==NULL 或 len==0 返回 MINI_ERR_INVAL; 从机 NACK 时返回 MINI_ERR_IO, 超时返回 MINI_ERR_TIMEOUT 并发送 STOP 释放总线。
 *        - 不应做: 不得在出错或 NACK 时遗漏 STOP/错误标志清理导致总线死锁。
 */
MINI_WEAK mt_err_t hal_i2c_sync(struct hal_i2c_dev *pdev, const uint8_t *tx, uint8_t *rx,
				size_t len, uint32_t timeout_ms)
{
	(void)pdev;
	(void)tx;
	(void)rx;
	(void)len;
	(void)timeout_ms;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief I2C 主机同步写
 * @note  平台内部约定:
 *        - 应做: pdev==NULL、tx==NULL 或 len==0 返回 MINI_ERR_INVAL; 从机无应答返回 MINI_ERR_IO, 超时返回 MINI_ERR_TIMEOUT, 出错后释放总线。
 *        - 不应做: 不得在 NACK 后继续死等 TXE 忽略超时。
 */
MINI_WEAK mt_err_t hal_i2c_write(struct hal_i2c_dev *pdev, const uint8_t *tx, size_t len,
				 uint32_t timeout_ms)
{
	(void)pdev;
	(void)tx;
	(void)len;
	(void)timeout_ms;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief I2C 主机同步读
 * @note  平台内部约定:
 *        - 应做: pdev==NULL、rx==NULL 或 len==0 返回 MINI_ERR_INVAL; 从机无应答返回 MINI_ERR_IO, 超时返回 MINI_ERR_TIMEOUT, 末字节发送 NACK + STOP。
 *        - 不应做: 不得在出错后遗留总线忙状态。
 */
MINI_WEAK mt_err_t hal_i2c_read(struct hal_i2c_dev *pdev, uint8_t *rx, size_t len,
				uint32_t timeout_ms)
{
	(void)pdev;
	(void)rx;
	(void)len;
	(void)timeout_ms;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief I2C DMA 写 (i2c_bus AUTO 模式会先尝试本接口)
 * @note  平台内部约定:
 *        - 应做: 支持 DMA 时完成发送; 未实现时必须返回 MINI_ERR_NOTSUPP (上层据此回退到 hal_i2c_write)。
 *        - 不应做: 未实现时不得返回 MINI_ERR_IO 或 MINI_ERR_INVAL (会阻断上层回退)。
 */
MINI_WEAK mt_err_t hal_i2c_dma_write(struct hal_i2c_dev *pdev, const uint8_t *tx, size_t len,
				     uint32_t timeout_ms)
{
	(void)pdev;
	(void)tx;
	(void)len;
	(void)timeout_ms;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief I2C DMA 读 (i2c_bus AUTO 模式会先尝试本接口)
 * @note  平台内部约定:
 *        - 应做: 支持 DMA 时完成接收; 未实现时必须返回 MINI_ERR_NOTSUPP (上层据此回退到 hal_i2c_read)。
 *        - 不应做: 未实现时不得返回 MINI_ERR_IO 或 MINI_ERR_INVAL (会阻断上层回退)。
 */
MINI_WEAK mt_err_t hal_i2c_dma_read(struct hal_i2c_dev *pdev, uint8_t *rx, size_t len,
				    uint32_t timeout_ms)
{
	(void)pdev;
	(void)rx;
	(void)len;
	(void)timeout_ms;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief I2C DMA 先写后读 (i2c_bus AUTO 模式会先尝试本接口)
 * @note  平台内部约定:
 *        - 应做: 支持 DMA 复合传输时完成写读; 未实现时必须返回 MINI_ERR_NOTSUPP (上层据此回退到 hal_i2c_sync)。
 *        - 不应做: 未实现时不得返回 MINI_ERR_IO 或 MINI_ERR_INVAL (会阻断上层回退)。
 */
MINI_WEAK mt_err_t hal_i2c_dma_write_then_read(struct hal_i2c_dev *pdev, const uint8_t *tx,
					       uint8_t *rx, size_t len, uint32_t timeout_ms)
{
	(void)pdev;
	(void)tx;
	(void)rx;
	(void)len;
	(void)timeout_ms;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief I2C 从机同步收发
 * @note  平台内部约定:
 *        - 应做: pdev==NULL、len==0 或自身地址未配置 (pdev->cfg.address==0) 必须先返回 MINI_ERR_INVAL, 不得进入总线等待。
 *        - 不应做: 不得在从机模式下主动发送 START/STOP 抢占总线。
 */
MINI_WEAK mt_err_t hal_i2c_slave_sync(struct hal_i2c_dev *pdev, const uint8_t *tx, uint8_t *rx,
				      size_t len, uint32_t timeout_ms)
{
	(void)pdev;
	(void)tx;
	(void)rx;
	(void)len;
	(void)timeout_ms;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief I2C 从机预装载发送数据
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 或 data==NULL 返回 MINI_ERR_INVAL; 预装待发数据供主机后续读走。
 *        - 不应做: 不得在此阻塞等待主机发起读请求。
 */
MINI_WEAK mt_err_t hal_i2c_slave_queue_tx(struct hal_i2c_dev *pdev, const uint8_t *data,
					  size_t len, uint32_t timeout_ms)
{
	(void)pdev;
	(void)data;
	(void)len;
	(void)timeout_ms;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 获取 I2C 从机传输结果
 * @note  平台内部约定:
 *        - 应做: pdev==NULL、rx_data==NULL 或 rx_cap==0 返回 MINI_ERR_INVAL; 拷贝接收数据并回传实际长度。
 *        - 不应做: 不得越界写入 rx_data (需受 rx_cap 限制)。
 */
MINI_WEAK mt_err_t hal_i2c_slave_get_trans_result(struct hal_i2c_dev *pdev, uint8_t *rx_data,
						  size_t rx_cap, size_t *trans_len,
						  uint32_t timeout_ms)
{
	(void)pdev;
	(void)rx_data;
	(void)rx_cap;
	(void)trans_len;
	(void)timeout_ms;
	return MINI_ERR_NOTSUPP;
}
#endif /* ESP_PLATFORM */
