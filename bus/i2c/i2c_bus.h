/**
 * @file i2c_bus.h
 * @author H-000-H
 * @brief I2C 总线 bus 层: host/client 池 + 同步传输 (poll/DMA)
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#ifndef I2C_BUS_H
#define I2C_BUS_H

#include "compiler_compat.h"
#include "hal_i2c.h"
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct device;
struct i2c_bus_client;

#define I2C_BUS_ROLE_MASTER HAL_I2C_BUS_ROLE_MASTER
#define I2C_BUS_ROLE_SLAVE HAL_I2C_BUS_ROLE_SLAVE

/* -------------------------------------------------------------------------- */
/*Host API (VFS 层调用)*/
/* -------------------------------------------------------------------------- */
/**
 * @brief I2C host 初始化 (config 类型直接用 hal_i2c_bus_config, bus 零翻译透传)
 * @param[in] pdev controller device (host)
 * @param[in] cfg host 配置 (VFS 填充 DTSI 硬件直投值)
 * @return 成功返回 MINI_OK, 失败返回 MINI_ERR_*
 */
mt_err_t i2c_bus_host_init(struct device		   *pdev,
			   const struct hal_i2c_bus_config *cfg) MINI_WARN_UNUSED_RESULT;
/**
 * @brief I2C host 反初始化 (ref_count > 0 时返回 BUSY)
 * @param[in] pdev controller device (host)
 * @return 成功返回 MINI_OK, BUSY 返回 MINI_ERR_BUSY, 失败返回 MINI_ERR_*
 */
mt_err_t i2c_bus_host_deinit(struct device *pdev) MINI_WARN_UNUSED_RESULT;
/**
 * @brief 查询 I2C host 角色 (master/slave)
 * @param[in] pdev controller device (host)
 * @return master 返回 I2C_BUS_ROLE_MASTER, slave 返回 I2C_BUS_ROLE_SLAVE, 失败返回 -1
 */
int i2c_bus_host_role(struct device *pdev) MINI_WARN_UNUSED_RESULT;
/* -------------------------------------------------------------------------- */

/*Client API (VFS 层调用)*/
/* -------------------------------------------------------------------------- */
/**
 * @brief I2C client 注册 (config 类型直接用 hal_i2c_device_config, bus 零翻译透传)
 * @param[in] pdev client device
 * @param[in] cfg client 配置 (VFS 填充 DTSI 硬件直投值)
 * @param[out] out 输出 i2c_bus_client 指针
 * @return 成功返回 MINI_OK, 失败返回 MINI_ERR_*
 */
mt_err_t i2c_bus_client_register(struct device *pdev, const struct hal_i2c_device_config *cfg,
				 struct i2c_bus_client **out) MINI_WARN_UNUSED_RESULT;
/**
 * @brief 注销 I2C client 并递减 host 引用计数 (ref_count -1, 清零槽位)
 * @param[in] pdev client device
 */
void i2c_bus_client_unregister(struct device *pdev);

/**
 * @brief 打开 I2C client 硬件 (幂等)
 * @param[in] pdev client device
 * @return 成功返回 MINI_OK, 失败返回 MINI_ERR_*
 */
mt_err_t i2c_bus_open(struct device *pdev) MINI_WARN_UNUSED_RESULT;
/**
 * @brief 关闭 I2C client 硬件 (幂等)
 * @param[in] pdev client device
 * @return 成功返回 MINI_OK, 失败返回 MINI_ERR_*
 */
mt_err_t i2c_bus_close(struct device *pdev) MINI_WARN_UNUSED_RESULT;

/**
 * @brief I2C 同步传输 (tx 非空 rx 空→写; tx 空 rx 非空→读; 两者非空→先写后读)
 * @param[in] pdev client device
 * @param[in] tx 发送缓冲区 (可 NULL)
 * @param[out] rx 接收缓冲区 (可 NULL)
 * @param[in] len 传输字节数
 * @param[in] timeout_ms 超时 (毫秒)
 * @return 成功返回 MINI_OK, 失败返回 MINI_ERR_*
 */
mt_err_t i2c_bus_transfer(struct device *pdev, const uint8_t *tx, uint8_t *rx, size_t len,
			  uint32_t timeout_ms, uint32_t xfer_mode) MINI_WARN_UNUSED_RESULT;
/**
 * @brief I2C 读数据
 * @param[in] pdev client device
 * @param[out] rx 接收缓冲区
 * @param[out] len 读取长度
 * @param[in] timeout_ms 超时 (毫秒)
 * @return 成功返回 MINI_OK, 失败返回 MINI_ERR_*
 */
mt_err_t i2c_bus_read(struct device *pdev, uint8_t *rx, size_t len, uint32_t timeout_ms,
		      uint32_t xfer_mode) MINI_WARN_UNUSED_RESULT;
/**
 * @brief I2C 写数据
 * @param[in] pdev client device
 * @param[in] tx 发送缓冲区
 * @param[in] len 写入长度
 * @param[in] timeout_ms 超时 (毫秒)
 * @return 成功返回 MINI_OK, 失败返回 MINI_ERR_*
 */
mt_err_t i2c_bus_write(struct device *pdev, const uint8_t *tx, size_t len, uint32_t timeout_ms,
		       uint32_t xfer_mode) MINI_WARN_UNUSED_RESULT;
/**
 * @brief I2C slave 模式同步传输 (转发到 HAL 从机原语)
 * @param[in] pdev client device
 * @param[in] tx 发送缓冲区
 * @param[out] rx 接收缓冲区
 * @param[in] len 传输字节数
 * @param[in] timeout_ms 超时 (毫秒)
 * @return 成功返回 MINI_OK, 平台未实现返回 MINI_ERR_NOTSUPP, 失败返回 MINI_ERR_*
 */
mt_err_t i2c_bus_slave_sync(struct device *pdev, const uint8_t *tx, uint8_t *rx, size_t len,
			    uint32_t timeout_ms) MINI_WARN_UNUSED_RESULT;
/**
 * @brief I2C slave 模式排队发送 (转发到 HAL 从机原语)
 * @param[in] pdev client device
 * @param[in] data 发送数据
 * @param[in] len 数据长度
 * @param[in] timeout_ms 超时 (毫秒)
 * @return 成功返回 MINI_OK, 平台未实现返回 MINI_ERR_NOTSUPP, 失败返回 MINI_ERR_*
 */
mt_err_t i2c_bus_slave_queue_tx(struct device *pdev, const uint8_t *data, size_t len,
				uint32_t timeout_ms) MINI_WARN_UNUSED_RESULT;
/**
 * @brief I2C slave 模式获取传输结果 (转发到 HAL 从机原语)
 * @param[in] pdev client device
 * @param[out] rx_data 接收缓冲区
 * @param[out] rx_cap 接收缓冲区容量
 * @param[out] trans_len 输出实际传输长度
 * @param[in] timeout_ms 超时 (毫秒)
 * @return 成功返回 MINI_OK, 平台未实现返回 MINI_ERR_NOTSUPP, 失败返回 MINI_ERR_*
 */
mt_err_t i2c_bus_slave_get_trans_result(struct device *pdev, uint8_t *rx_data, size_t rx_cap,
					size_t	*trans_len,
					uint32_t timeout_ms) MINI_WARN_UNUSED_RESULT;
/* -------------------------------------------------------------------------- */

#ifdef __cplusplus
}
#endif

#endif /* I2C_BUS_H */
