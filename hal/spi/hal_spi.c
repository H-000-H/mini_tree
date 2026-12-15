/**
 * @file hal_spi.c
 * @author H-000-H
 * @brief hal spi 实现
 * @note Weak empty HAL stub — board overrides.
 *       移植时直接复制本文件为板级强实现, 按各函数 Doxygen @note 平台内部约定实现。
 * @copyright SPDX-License-Identifier: Apache-2.0
 
 *
 * +-------------------------------------------------------------------------------------------------------------------------+
 * | VFS (vfs-spi.c) DTS -> HAL 字段映射                                                                                     |
 * +-------------+---------------------------------------------------+-------------------------------------------------------+
 * | 级别        | DTS 属性                                          | HAL 配置字段                                          |
 * +-------------+---------------------------------------------------+-------------------------------------------------------+
 * | Host 必选   | spi-base / spi-clk                                | cfg.spi / cfg.spi_clk_periph                          |
 * | Host 必选   | mosi/miso/sclk-{port,pin,clk,af}                  | cfg.{mosi,miso,sclk}.*                                |
 * | Host 可选   | mosi/miso/sclk-{output-type,speed,mode,pull}      | cfg.{mosi,miso,sclk}.*                                |
 * | Host 可选   | irqn / irq-priority / it-enable                   | cfg.{irqn,irq_priority,it_enable}                     |
 * | Host 可选   | max-trans(fer)-buffer / dma-{tx,rx}-cfg[14]       | cfg.{max_transfer_sz,dma_tx,dma_rx}                   |
 * | Client 必选 | cs-{port,pin,clk} / spi-mode / spi-max-frequency  | dev_cfg.{cs_*,mode,clock_speed_hz}                    |
 * | Client 可选 | transfer-direction / data-width / nss / bit-order | dev_cfg.{transfer_direction,data_width,nss,bit_order} |
 * | Client 可选 | crc-calculation / crc-poly / standard             | dev_cfg.{crc_calculation,crc_poly,standard}           |
 * +-------------+---------------------------------------------------+-------------------------------------------------------+
 */

#include "hal_spi.h"

#include "compiler_compat.h"
#include "status.h"

#if defined(ESP_PLATFORM)
/* ESP-IDF 构建: 本文件编译为空 — hal_* 由板级组件 (如 hal_esp32s3) 提供 strong
 * 实现, 缺失直接链接报错, 杜绝静默 MINI_ERR_NOTSUPP。非 ESP 构建保留 weak stub 兜底。 */
#else
/**
 * @brief 初始化 SPI 总线主机对象 (spi_bus_host_init 调用, 仅绑定与缓存)
 * @note  平台内部约定:
 *        - 应做: host==NULL 或 cfg==NULL 返回 MINI_ERR_INVAL; 缓存 host->spi 与 cfg 并置 host->bus_ready=false; 支持重复调用恢复配置。
 *        - 不应做: 不得在此使能 SPI 外设或拉动 CS 引脚 (由 dev_hw_open 统一配置引脚与上电)。
 */
MINI_WEAK mt_err_t hal_spi_bus_host_init(struct hal_spi_bus_host *host, int hw_idx,
					 const struct hal_spi_bus_config *cfg)
{
	(void)host;
	(void)hw_idx;
	(void)cfg;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 反初始化 SPI 总线主机对象
 * @note  平台内部约定:
 *        - 应做: host==NULL 返回 MINI_ERR_INVAL; 关闭 SPI 控制器并清 host->bus_ready=false。
 *        - 不应做: 不得在未检查引用时破坏其它未关闭外设的共享总线时钟。
 */
MINI_WEAK mt_err_t hal_spi_bus_host_deinit(struct hal_spi_bus_host *host)
{
	(void)host;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 初始化并绑定 SPI 从设备到总线主机
 * @note  平台内部约定:
 *        - 应做: pdev==NULL、host==NULL 或 dev_cfg==NULL 返回 MINI_ERR_INVAL; 绑定 pdev->ctlr=host 与设备配置。
 *        - 不应做: 不得在此直接操作 SPI 控制器寄存器或拉低片选。
 */
MINI_WEAK mt_err_t hal_spi_dev_init(struct hal_spi_dev *pdev, struct hal_spi_bus_host *host,
				    const struct hal_spi_device_config *dev_cfg)
{
	(void)pdev;
	(void)host;
	(void)dev_cfg;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 打开 SPI 设备并配置硬件参数 (支持运行期改 cfg 后再次调用重配)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 配好 MOSI/MISO/SCLK 复用、初始化 CS 为高电平空闲态、
 *          按 dev->cfg 应用位宽/位序/速率并使能 SPI, 置 host->bus_ready=true、host->hw_inited=true 并维护 ref_count。
 *        - 不应做: 运行期重配再次调用时不得丢失主机角色位 (Master) 或误将 CS 拉低。
 */
MINI_WEAK mt_err_t hal_spi_dev_hw_open(struct hal_spi_dev *pdev)
{
	(void)pdev;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 关闭 SPI 设备硬件
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 关闭 SPI 使能位 (如 SPE=0) 并确保 CS 维持高电平空闲态。
 *        - 不应做: 不得在关闭时释放 CS 引脚为低电平或悬空输入导致从机误选中。
 */
MINI_WEAK mt_err_t hal_spi_dev_hw_close(struct hal_spi_dev *pdev)
{
	(void)pdev;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief SPI 同步传输
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 或 len==0 返回 MINI_ERR_INVAL; 同时支持全双工、仅 TX (rx==NULL) 与仅 RX (tx==NULL),
 *          传输前拉低 CS、结束后释放 CS 高电平。
 *        - 不应做: 不得在 tx==NULL 或 rx==NULL 时解引用空指针 (仅 RX 时应发送 dummy 字节如 0xFF 驱动时钟)。
 */
MINI_WEAK mt_err_t hal_spi_sync(struct hal_spi_dev *pdev, const uint8_t *tx, uint8_t *rx,
				size_t len, uint32_t timeout_ms, uint32_t xfer_mode)
{
	(void)pdev;
	(void)tx;
	(void)rx;
	(void)len;
	(void)timeout_ms;
	(void)xfer_mode;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief SPI 异步传输
 * @note  平台内部约定:
 *        - 应做: 支持异步/DMA 时非阻塞启动; 未实现时必须返回 MINI_ERR_NOTSUPP (供上层自动回退到同步路径)。
 *        - 不应做: 不得在异步接口内阻塞等待传输完成。
 */
MINI_WEAK mt_err_t hal_spi_transfer_async(struct hal_spi_dev *pdev, const uint8_t *tx, uint8_t *rx,
					  size_t len, hal_spi_callback_t cb, void *userdata)
{
	(void)pdev;
	(void)tx;
	(void)rx;
	(void)len;
	(void)cb;
	(void)userdata;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief SPI 轮询等待传输完成
 * @note  平台内部约定:
 *        - 应做: 支持异步/轮询机制时等待完成并释放 CS; 未实现时必须返回 MINI_ERR_NOTSUPP。
 *        - 不应做: 不得在未实现时返回 MINI_OK 假成功。
 */
MINI_WEAK mt_err_t hal_spi_transfer_poll(struct hal_spi_dev *pdev, uint32_t timeout_ms)
{
	(void)pdev;
	(void)timeout_ms;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 获取 SPI 异步传输结果
 * @note  平台内部约定:
 *        - 应做: 支持异步传输时回传实际接收长度; 未实现时必须返回 MINI_ERR_NOTSUPP。
 *        - 不应做: 不得越界写入 rx_data (需受 rx_cap 限制)。
 */
MINI_WEAK mt_err_t hal_spi_get_trans_result(struct hal_spi_dev *pdev, uint8_t *rx_data,
					    size_t rx_cap, size_t *trans_len, uint32_t timeout_ms)
{
	(void)pdev;
	(void)rx_data;
	(void)rx_cap;
	(void)trans_len;
	(void)timeout_ms;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief SPI 从机同步传输
 * @note  平台内部约定:
 *        - 应做: 支持从机模式时在超时内完成主从交换; 未实现时必须返回 MINI_ERR_NOTSUPP。
 *        - 不应做: 不得在从机模式下主动拉低片选或输出 SCLK。
 */
MINI_WEAK mt_err_t hal_spi_slave_sync(struct hal_spi_dev *pdev, const uint8_t *tx, uint8_t *rx,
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
 * @brief SPI 从机预装载 TX 数据
 * @note  平台内部约定:
 *        - 应做: 支持从机模式时预装发送 FIFO/DMA; 未实现时必须返回 MINI_ERR_NOTSUPP。
 *        - 不应做: 不得阻塞等待主机发起时钟。
 */
MINI_WEAK mt_err_t hal_spi_slave_queue_tx(struct hal_spi_dev *pdev, const uint8_t *data, size_t len,
					  uint32_t timeout_ms)
{
	(void)pdev;
	(void)data;
	(void)len;
	(void)timeout_ms;
	return MINI_ERR_NOTSUPP;
}
#endif /* ESP_PLATFORM */
