/**
 * @file vfs-spi.c
 * @author H-000-H
 * @brief vfs-spi 实现
 * @note SPI VFS 实现 — SPI 总线子系统 VFS 层
 * @note 两层结构:
 * @note - Host VFS:   DTS 解析 + spi_bus_host_init (controller driver)
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "vfs-spi.h"

#include "board_define_spi.h"
#include "compiler_compat.h"
#include "dev_lifecycle.h"
#include "device.h"
#include "driver.h"
#include "dt_config_gen.h"
#include "mini_slot.h"
#include "spi_bus.h"
#include "status.h"
#include "system_log.h"
#include <string.h>

/* -------------------------------------------------------------------------- */
/*Host VFS*/
/* -------------------------------------------------------------------------- */
/* 池大小宏见 board_define_spi.h (数量由 DTS 节点数自动生成) */

struct vfs_spi_priv {
	/* DTS 配置由 spi_bus_host_init 复制进 HAL host; 此处不再保留第二份 236B 副本 */
	int pool_idx; /**< 池索引 */
};

static struct vfs_spi_priv	      spi_priv_pool[SPI_VFS_PRIV_COUNT] MINI_ALIGNED(4);
static uint8_t			      spi_priv_used[SPI_VFS_PRIV_COUNT] MINI_ALIGNED(4);
static mini_slot_t spi_priv_pool_ctrl MINI_ALIGNED(4);
static const char *const	      host_tag = "spi_vfs_host";

/**
 * @brief SPI Host VFS 私有数据池启动初始化
 */
mini_pre_execution(MINI_PRE_EXEC_PRIO_RES_POOL) static void vfs_spi_priv_pool_init(void)
{
	MINI_IGNORE_RESULT(mini_slot_init(&spi_priv_pool_ctrl, spi_priv_used, SPI_VFS_PRIV_COUNT));
}

/**
 * @brief 解析 SPI Host DTS 属性 (硬件直投值), 填入 hal_spi_bus_config
 * @param[in] pdev 设备对象指针
 * @param[in] cfg 配置结构指针
 * @param[in] bus_role 总线角色 (MASTER/SLAVE)
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
#if !defined(DTC_GEN_SPI_DMA_USED) || DTC_GEN_SPI_DMA_USED
static void spi_parse_dma_cfg(struct device *pdev, const char *key, struct hal_spi_dma_config *dma)
{
	int dma_arr[14];
	int result = device_get_prop_int_array(pdev, key, dma_arr, 14);
	if (result < 6)
		return;
	dma->dma_handle	     = (uintptr_t)dma_arr[0];
	dma->dma_stream	     = (uint32_t)dma_arr[1];
	dma->dma_channel     = (uint32_t)dma_arr[2];
	dma->dma_priority    = (uint32_t)dma_arr[3];
	dma->dma_memory_size = (uint32_t)dma_arr[4];
	dma->dma_enable	     = (uint32_t)dma_arr[5];
	if (result >= 14) {
		dma->dma_mode		  = (uint32_t)dma_arr[6];
		dma->dma_periph_inc	  = (uint32_t)dma_arr[7];
		dma->dma_mem_inc	  = (uint32_t)dma_arr[8];
		dma->dma_periph_data_size = (uint32_t)dma_arr[9];
		dma->dma_fifo_mode	  = (uint32_t)dma_arr[10];
		dma->dma_fifo_threshold	  = (uint32_t)dma_arr[11];
		dma->dma_mem_burst	  = (uint32_t)dma_arr[12];
		dma->dma_periph_burst	  = (uint32_t)dma_arr[13];
	}
}
#endif

static mt_err_t vfs_spi_priv_parse_dts(struct device *pdev, struct hal_spi_bus_config *cfg,
				       int bus_role)
{
	static const struct device_int_prop_desc spi_props[] = {
		{ "spi-base", offsetof(struct hal_spi_bus_config, spi),
		  sizeof(((struct hal_spi_bus_config *)0)->spi), 1U },
		{ "spi-clk", offsetof(struct hal_spi_bus_config, spi_clk_periph),
		  sizeof(((struct hal_spi_bus_config *)0)->spi_clk_periph), 1U },
		{ "mosi-port", offsetof(struct hal_spi_bus_config, mosi.port),
		  sizeof(((struct hal_spi_bus_config *)0)->mosi.port), 1U },
		{ "mosi-pin", offsetof(struct hal_spi_bus_config, mosi.pin),
		  sizeof(((struct hal_spi_bus_config *)0)->mosi.pin), 1U },
		{ "mosi-clk", offsetof(struct hal_spi_bus_config, mosi.clk_bus),
		  sizeof(((struct hal_spi_bus_config *)0)->mosi.clk_bus), 1U },
		{ "mosi-af", offsetof(struct hal_spi_bus_config, mosi.af),
		  sizeof(((struct hal_spi_bus_config *)0)->mosi.af), 1U },
		{ "miso-port", offsetof(struct hal_spi_bus_config, miso.port),
		  sizeof(((struct hal_spi_bus_config *)0)->miso.port), 1U },
		{ "miso-pin", offsetof(struct hal_spi_bus_config, miso.pin),
		  sizeof(((struct hal_spi_bus_config *)0)->miso.pin), 1U },
		{ "miso-clk", offsetof(struct hal_spi_bus_config, miso.clk_bus),
		  sizeof(((struct hal_spi_bus_config *)0)->miso.clk_bus), 1U },
		{ "miso-af", offsetof(struct hal_spi_bus_config, miso.af),
		  sizeof(((struct hal_spi_bus_config *)0)->miso.af), 1U },
		{ "sclk-port", offsetof(struct hal_spi_bus_config, sclk.port),
		  sizeof(((struct hal_spi_bus_config *)0)->sclk.port), 1U },
		{ "sclk-pin", offsetof(struct hal_spi_bus_config, sclk.pin),
		  sizeof(((struct hal_spi_bus_config *)0)->sclk.pin), 1U },
		{ "sclk-clk", offsetof(struct hal_spi_bus_config, sclk.clk_bus),
		  sizeof(((struct hal_spi_bus_config *)0)->sclk.clk_bus), 1U },
		{ "sclk-af", offsetof(struct hal_spi_bus_config, sclk.af),
		  sizeof(((struct hal_spi_bus_config *)0)->sclk.af), 1U },
		{ "mosi-output-type", offsetof(struct hal_spi_bus_config, mosi.output_type),
		  sizeof(((struct hal_spi_bus_config *)0)->mosi.output_type), 0U },
		{ "mosi-speed", offsetof(struct hal_spi_bus_config, mosi.speed),
		  sizeof(((struct hal_spi_bus_config *)0)->mosi.speed), 0U },
		{ "mosi-mode", offsetof(struct hal_spi_bus_config, mosi.mode),
		  sizeof(((struct hal_spi_bus_config *)0)->mosi.mode), 0U },
		{ "mosi-pull", offsetof(struct hal_spi_bus_config, mosi.pull),
		  sizeof(((struct hal_spi_bus_config *)0)->mosi.pull), 0U },
		{ "miso-output-type", offsetof(struct hal_spi_bus_config, miso.output_type),
		  sizeof(((struct hal_spi_bus_config *)0)->miso.output_type), 0U },
		{ "miso-speed", offsetof(struct hal_spi_bus_config, miso.speed),
		  sizeof(((struct hal_spi_bus_config *)0)->miso.speed), 0U },
		{ "miso-mode", offsetof(struct hal_spi_bus_config, miso.mode),
		  sizeof(((struct hal_spi_bus_config *)0)->miso.mode), 0U },
		{ "miso-pull", offsetof(struct hal_spi_bus_config, miso.pull),
		  sizeof(((struct hal_spi_bus_config *)0)->miso.pull), 0U },
		{ "sclk-output-type", offsetof(struct hal_spi_bus_config, sclk.output_type),
		  sizeof(((struct hal_spi_bus_config *)0)->sclk.output_type), 0U },
		{ "sclk-speed", offsetof(struct hal_spi_bus_config, sclk.speed),
		  sizeof(((struct hal_spi_bus_config *)0)->sclk.speed), 0U },
		{ "sclk-mode", offsetof(struct hal_spi_bus_config, sclk.mode),
		  sizeof(((struct hal_spi_bus_config *)0)->sclk.mode), 0U },
		{ "sclk-pull", offsetof(struct hal_spi_bus_config, sclk.pull),
		  sizeof(((struct hal_spi_bus_config *)0)->sclk.pull), 0U },
		{ "irqn", offsetof(struct hal_spi_bus_config, irqn),
		  sizeof(((struct hal_spi_bus_config *)0)->irqn), 0U },
		{ "irq-priority", offsetof(struct hal_spi_bus_config, irq_priority),
		  sizeof(((struct hal_spi_bus_config *)0)->irq_priority), 0U },
		{ "it-enable", offsetof(struct hal_spi_bus_config, it_enable),
		  sizeof(((struct hal_spi_bus_config *)0)->it_enable), 0U },
		{ "dma-tx-irqn", offsetof(struct hal_spi_bus_config, dma_tx_irqn),
		  sizeof(((struct hal_spi_bus_config *)0)->dma_tx_irqn), 0U },
		{ "dma-rx-irqn", offsetof(struct hal_spi_bus_config, dma_rx_irqn),
		  sizeof(((struct hal_spi_bus_config *)0)->dma_rx_irqn), 0U },
	};

	mini_mem_set(cfg, 0, sizeof(*cfg));
	cfg->irqn	 = -1;
	cfg->dma_tx_irqn = -1;
	cfg->dma_rx_irqn = -1;

	if (device_read_int_props(pdev, spi_props, sizeof(spi_props) / sizeof(spi_props[0]), cfg) !=
	    MINI_OK)
		return MINI_ERR_INVAL;

	cfg->bus_role = bus_role;

	{
		int max_transfer_sz = 0;
		MINI_IGNORE_RESULT(device_get_prop_int(pdev, "max-trans-buffer", &max_transfer_sz));
		if (max_transfer_sz <= 0)
			MINI_IGNORE_RESULT(
				device_get_prop_int(pdev, "max-transfer-buffer", &max_transfer_sz));
		cfg->max_transfer_sz = (size_t)(max_transfer_sz > 0 ? max_transfer_sz : 0);
	}

#if !defined(DTC_GEN_SPI_DMA_USED) || DTC_GEN_SPI_DMA_USED
	spi_parse_dma_cfg(pdev, "dma-tx-cfg", &cfg->dma_tx);
	spi_parse_dma_cfg(pdev, "dma-rx-cfg", &cfg->dma_rx);
#endif

	return MINI_OK;
}

/**
 * @brief SPI Host VFS 探测实现: 申请池槽, 解析 DTS, 调用 spi_bus_host_init
 * @param[in] pdev 设备对象指针
 * @param[in] bus_role 总线角色 (MASTER/SLAVE)
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
static mt_err_t vfs_spi_priv_probe_impl(struct device *pdev, int bus_role)
{
	struct vfs_spi_priv	 *priv;
	struct hal_spi_bus_config cfg;
	int			  pool_idx;
	int			  ret;

	priv = (struct vfs_spi_priv *)device_pool_claim(pdev, MINI_TREE_DEVICE_MAGIC_OF(spi),
						       &spi_priv_pool_ctrl, spi_priv_pool,
						       sizeof(spi_priv_pool[0]), &pool_idx);
	if (!priv)
		return pdev ? MINI_ERR_NOMEM : MINI_ERR_INVAL;
	priv->pool_idx = pool_idx;

	ret = vfs_spi_priv_parse_dts(pdev, &cfg, bus_role);
	if (ret != MINI_OK)
		goto err_pool;

	ret = spi_bus_host_init(pdev, &cfg);
	if (ret != MINI_OK)
		goto err_pool;

	if (device_set_priv(pdev, priv) != MINI_OK) {
		ret = MINI_ERR_IO;
		goto err_bus;
	}

	MT_LOG_INFO(host_tag, "probe OK: %s role=%s", device_get_name(pdev),
		    bus_role == SPI_BUS_ROLE_MASTER ? "master" : "slave");
	return MINI_OK;

err_bus:
	MINI_IGNORE_RESULT(spi_bus_host_deinit(pdev));
err_pool:
	MINI_IGNORE_RESULT(mini_slot_release(&spi_priv_pool_ctrl, pool_idx));
	return ret;
}

/**
 * @brief SPI Host Master 角色探测入口
 * @param[in] pdev 设备对象指针
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
MINI_WEAK mt_err_t vfs_spi_priv_probe_master(struct device *pdev)
{
	return vfs_spi_priv_probe_impl(pdev, SPI_BUS_ROLE_MASTER);
}

/**
 * @brief SPI Host Slave 角色探测入口
 * @param[in] pdev 设备对象指针
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
MINI_WEAK mt_err_t vfs_spi_priv_probe_slave(struct device *pdev)
{
	return vfs_spi_priv_probe_impl(pdev, SPI_BUS_ROLE_SLAVE);
}

/**
 * @brief SPI Host 设备移除: remove_start → ops_unregister → remove_drain → host_deinit → 释放池槽
 * @param[in] pdev 设备对象指针
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
MINI_WEAK mt_err_t vfs_spi_priv_remove(struct device *pdev)
{
	struct vfs_spi_priv  *priv;
	struct dev_lifecycle *lc;
	int		      pool_idx;
	int		      ret;

	if (!pdev)
		return MINI_ERR_INVAL;

	priv = (struct vfs_spi_priv *)device_get_priv(pdev);
	if (IS_ERR(priv))
		return PTR_ERR(priv);

	lc = device_lc(pdev);
	if (IS_ERR(lc))
		return PTR_ERR(lc);

	pool_idx = priv->pool_idx;

	dev_lc_remove_start(lc);
	device_ops_unregister(pdev);

	if (dev_lc_remove_drain(lc, MINI_WAIT_FOREVER) != MINI_OK) {
		dev_lc_remove_finish(lc);
		return MINI_ERR_IO;
	}

	ret = spi_bus_host_deinit(pdev);
	if (ret != MINI_OK) {
		MT_LOG_ERROR(host_tag, "host remove busy: %s (ret=%d) — keeping resources",
			     device_get_name(pdev), ret);
		dev_lc_remove_finish(lc);
		return ret;
	}

	mini_mem_set(priv, 0, sizeof(*priv));
	MINI_IGNORE_RESULT(mini_slot_release(&spi_priv_pool_ctrl, pool_idx));

	dev_lc_remove_finish(lc);
	return MINI_OK;
}
/* -------------------------------------------------------------------------- */
/*Client VFS (master + slave unified)*/
/* -------------------------------------------------------------------------- */
/* client 池宏见 board_define_spi.h */

struct spi_vfs_client {
	struct file_operations	     ops;	/**< VFS 操作表 */
	struct spi_bus_client	    *bus_cli;	/**< O(1) 总线客户端句柄 */
	int			     role;	/**< SPI_BUS_ROLE_MASTER / SLAVE, probe 时设置 */
	uint32_t		     xfer_mode; /**< SPI_XFER_*; write/read 默认 AUTO, ioctl 可改 */
	int			     pool_idx;	/**< 池索引 */
};

static struct spi_vfs_client	    client_pool[SPI_VFS_CLIENT_COUNT] MINI_ALIGNED(4);
static uint8_t			    client_used[SPI_VFS_CLIENT_COUNT] MINI_ALIGNED(4);
static mini_slot_t client_pool_ctrl MINI_ALIGNED(4);
static const char *const	    client_tag = "spi_vfs_client";

/**
 * @brief SPI Client VFS 私有数据池启动初始化
 */
mini_pre_execution(MINI_PRE_EXEC_PRIO_DRIVER_POOL) static void spi_vfs_client_pool_init(void)
{
	MINI_IGNORE_RESULT(mini_slot_init(&client_pool_ctrl, client_used, SPI_VFS_CLIENT_COUNT));
}

/* -------------------------------------------------------------------------- */
/*open / close (master/slave 统一)*/
/* -------------------------------------------------------------------------- */
/**
 * @brief SPI Client 设备打开操作 (引用计数, 首次打开时调用 spi_bus_open)
 * @param[in] pdev 设备对象指针
 * @param[in] arg 命令参数指针
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
static mt_err_t spi_vfs_open(struct device *pdev, uint32_t flags)
{
	struct spi_vfs_client *priv;
	struct dev_lifecycle  *lc;
	int		       first;
	int		       ret;

	MINI_IGNORE_RESULT(flags);
	if (!pdev || !pdev->ops)
		return MINI_ERR_INVAL;

	priv = container_of(pdev->ops, struct spi_vfs_client, ops);
	lc   = device_lc(pdev);
	if (IS_ERR(lc))
		return PTR_ERR(lc);

	first = dev_lc_open_begin(lc);
	if (first < 0)
		return first;

	ret = MINI_OK;
	if (first == 1) {
		ret = spi_bus_open(priv->bus_cli);
		if (ret != MINI_OK)
			dev_lc_open_abort(lc);
	}

	if (ret == MINI_OK)
		dev_lc_open_end(lc);

	return ret;
}

/**
 * @brief SPI Client 设备关闭操作 (引用计数, 末次关闭时调用 spi_bus_close)
 * @param[in] pdev 设备对象指针
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
static mt_err_t spi_vfs_close(struct device *pdev)
{
	struct spi_vfs_client *priv;
	struct dev_lifecycle  *lc;
	int		       last;

	if (!pdev || !pdev->ops)
		return MINI_ERR_INVAL;

	priv = container_of(pdev->ops, struct spi_vfs_client, ops);
	lc   = device_lc(pdev);
	if (IS_ERR(lc))
		return PTR_ERR(lc);

	last = dev_lc_close_begin(lc);
	if (last < 0)
		return last;

	if (last)
		MINI_IGNORE_RESULT(spi_bus_close(priv->bus_cli));

	dev_lc_close_end(lc);
	return MINI_OK;
}

/* -------------------------------------------------------------------------- */
/*write / read (master: xfer_mode 默认 AUTO; slave: slave_sync)*/
/* -------------------------------------------------------------------------- */
/**
 * @brief SPI Client 设备写操作 (按 role 分派: master=spi_bus_transfer, slave=spi_bus_slave_sync)
 * @param[in] pdev 设备对象指针
 * @param[in] buffer 发送数据缓冲
 * @param[in] len 数据长度 (字节, 0 直接返回成功)
 * @param[in] timeout_ms 超时 (毫秒)
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
static int spi_vfs_write(struct device *pdev, const void *buffer, size_t len, uint32_t timeout_ms)
{
	struct spi_vfs_client *priv;
	struct dev_lifecycle  *lc;
	int		       ret;

	if (!pdev || !pdev->ops)
		return MINI_ERR_INVAL;

	priv = container_of(pdev->ops, struct spi_vfs_client, ops);
	lc   = device_lc(pdev);
	if (IS_ERR(lc))
		return PTR_ERR(lc);

	ret = dev_lc_io_begin(lc);
	if (ret != MINI_OK)
		return ret;

	if (len == 0) {
		dev_lc_io_end(lc);
		return MINI_OK;
	}
	if (!buffer) {
		dev_lc_io_end(lc);
		return MINI_ERR_INVAL;
	}

	if (priv->role == SPI_BUS_ROLE_MASTER)
		ret = spi_bus_transfer(priv->bus_cli, (const uint8_t *)buffer, NULL, len,
				       timeout_ms, priv->xfer_mode);
	else
		ret = spi_bus_slave_sync(priv->bus_cli, (const uint8_t *)buffer, NULL, len,
					 timeout_ms);

	dev_lc_io_end(lc);
	return ret;
}

/**
 * @brief SPI Client 设备读操作 (按 role 分派: master=spi_bus_transfer, slave=spi_bus_slave_sync)
 * @param[in] pdev 设备对象指针
 * @param[in] buffer 接收数据缓冲
 * @param[in] len 数据长度 (字节, 0 直接返回成功)
 * @param[in] timeout_ms 超时 (毫秒)
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
static int spi_vfs_read(struct device *pdev, void *buffer, size_t len, uint32_t timeout_ms)
{
	struct spi_vfs_client *priv;
	struct dev_lifecycle  *lc;
	int		       ret;

	if (!pdev || !pdev->ops)
		return MINI_ERR_INVAL;

	priv = container_of(pdev->ops, struct spi_vfs_client, ops);
	lc   = device_lc(pdev);
	if (IS_ERR(lc))
		return PTR_ERR(lc);

	ret = dev_lc_io_begin(lc);
	if (ret != MINI_OK)
		return ret;

	if (len == 0) {
		dev_lc_io_end(lc);
		return MINI_OK;
	}
	if (!buffer) {
		dev_lc_io_end(lc);
		return MINI_ERR_INVAL;
	}

	if (priv->role == SPI_BUS_ROLE_MASTER)
		ret = spi_bus_transfer(priv->bus_cli, NULL, (uint8_t *)buffer, len, timeout_ms,
				       priv->xfer_mode);
	else
		ret = spi_bus_slave_sync(priv->bus_cli, NULL, (uint8_t *)buffer, len, timeout_ms);

	dev_lc_io_end(lc);
	return ret;
}

/* -------------------------------------------------------------------------- */
/*ioctl 命令映射表*/
/* -------------------------------------------------------------------------- */
typedef mt_err_t (*spi_ioctl_fn_t)(struct device *pdev, void *arg, size_t arg_len,
				   uint32_t timeout_ms);

struct spi_ioctl_map {
	spi_ioctl_fn_t handler; /**< ioctl 处理函数 */
};

/**
 * @brief SPI 命令处理: 全双工传输
 * @param[in] pdev 设备对象指针
 * @param[in] arg 命令参数指针
 * @param[in] arg_len 参数长度
 * @param[in] timeout_ms 超时 (毫秒)
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
static mt_err_t spi_cmd_transfer(struct device *pdev, void *arg, size_t arg_len,
				 uint32_t timeout_ms)
{
	const struct spi_transfer_arg *ta = (const struct spi_transfer_arg *)arg;
	struct spi_vfs_client	      *priv;
	uint32_t		       mode;

	if (!pdev || !pdev->ops || !ta || arg_len < sizeof(*ta))
		return MINI_ERR_INVAL;

	priv = container_of(pdev->ops, struct spi_vfs_client, ops);
	/* arg.xfer_mode==AUTO 时沿用 client 偏好; 非 AUTO 为单次覆盖 */
	mode = (ta->xfer_mode == SPI_XFER_AUTO) ? priv->xfer_mode : ta->xfer_mode;
	if (mode > SPI_XFER_DMA)
		return MINI_ERR_INVAL;

	return spi_bus_transfer(priv->bus_cli, ta->tx, ta->rx, ta->len, timeout_ms, mode);
}

/**
 * @brief 设置 write/read/默认 transfer 的传输路径偏好
 * @param[in] pdev 设备对象指针
 * @param[in] arg 命令参数指针 (spi_xfer_mode_arg)
 * @param[in] arg_len 参数长度
 * @param[in] timeout_ms 超时 (未使用)
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
static mt_err_t spi_cmd_set_xfer_mode(struct device *pdev, void *arg, size_t arg_len,
				      uint32_t timeout_ms)
{
	const struct spi_xfer_mode_arg *ma = (const struct spi_xfer_mode_arg *)arg;
	struct spi_vfs_client	       *priv;

	MINI_IGNORE_RESULT(timeout_ms);
	if (!pdev || !pdev->ops || !ma || arg_len < sizeof(*ma))
		return MINI_ERR_INVAL;
	if (ma->xfer_mode > SPI_XFER_DMA)
		return MINI_ERR_INVAL;

	priv		= container_of(pdev->ops, struct spi_vfs_client, ops);
	priv->xfer_mode = ma->xfer_mode;
	return MINI_OK;
}

/**
 * @brief 查询当前传输路径偏好
 * @param[in] pdev 设备对象指针
 * @param[in] arg 命令参数指针 (spi_xfer_mode_arg, 输出 xfer_mode)
 * @param[in] arg_len 参数长度
 * @param[in] timeout_ms 超时 (未使用)
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
static mt_err_t spi_cmd_get_xfer_mode(struct device *pdev, void *arg, size_t arg_len,
				      uint32_t timeout_ms)
{
	struct spi_xfer_mode_arg *ma = (struct spi_xfer_mode_arg *)arg;
	struct spi_vfs_client	 *priv;

	MINI_IGNORE_RESULT(timeout_ms);
	if (!pdev || !pdev->ops || !ma || arg_len < sizeof(*ma))
		return MINI_ERR_INVAL;

	priv	      = container_of(pdev->ops, struct spi_vfs_client, ops);
	ma->xfer_mode = priv->xfer_mode;
	return MINI_OK;
}

/**
 * @brief Master 异步提交: 立即返回, 完成经 cb (可能在 ISR)
 * @param[in] pdev 设备对象指针
 * @param[in] arg 命令参数指针 (spi_transfer_async_arg)
 * @param[in] arg_len 参数长度
 * @param[in] timeout_ms 超时 (未使用)
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
static mt_err_t spi_cmd_transfer_async(struct device *pdev, void *arg, size_t arg_len,
				       uint32_t timeout_ms)
{
	const struct spi_transfer_async_arg *aa = (const struct spi_transfer_async_arg *)arg;
	struct spi_vfs_client		    *priv;

	MINI_IGNORE_RESULT(timeout_ms);
	if (!pdev || !pdev->ops || !aa || arg_len < sizeof(*aa) || aa->len == 0)
		return MINI_ERR_INVAL;
	if (!aa->tx && !aa->rx)
		return MINI_ERR_INVAL;

	priv = container_of(pdev->ops, struct spi_vfs_client, ops);
	return spi_bus_transfer_async(priv->bus_cli, aa->tx, aa->rx, aa->len, aa->cb,
				      aa->userdata);
}

/**
 * @brief 等待异步传输完成 (timeout_ms 来自 ioctl)
 * @param[in] pdev 设备对象指针
 * @param[in] arg 命令参数指针 (未使用)
 * @param[in] arg_len 参数长度 (未使用)
 * @param[in] timeout_ms 超时 (毫秒)
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
static mt_err_t spi_cmd_async_wait(struct device *pdev, void *arg, size_t arg_len,
				   uint32_t timeout_ms)
{
	struct spi_vfs_client *priv;

	MINI_IGNORE_RESULT(arg);
	MINI_IGNORE_RESULT(arg_len);
	if (!pdev || !pdev->ops)
		return MINI_ERR_INVAL;
	priv = container_of(pdev->ops, struct spi_vfs_client, ops);
	return spi_bus_transfer_poll(priv->bus_cli, timeout_ms);
}

/**
 * @brief Slave 发送队列入队
 * @param[in] pdev 设备对象指针
 * @param[in] arg 命令参数指针 (spi_queue_arg)
 * @param[in] arg_len 参数长度
 * @param[in] timeout_ms 超时 (毫秒)
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
static mt_err_t spi_cmd_queue_tx(struct device *pdev, void *arg, size_t arg_len,
				 uint32_t timeout_ms)
{
	const struct spi_queue_arg *qa = (const struct spi_queue_arg *)arg;
	struct spi_vfs_client	   *priv;

	if (!pdev || !pdev->ops || !qa || arg_len < sizeof(*qa) || !qa->data || qa->len == 0)
		return MINI_ERR_INVAL;
	priv = container_of(pdev->ops, struct spi_vfs_client, ops);
	return spi_bus_slave_queue_tx(priv->bus_cli, qa->data, qa->len, timeout_ms);
}

/**
 * @brief 获取 Slave 传输结果
 * @param[in] pdev 设备对象指针
 * @param[in] arg 命令参数指针 (spi_trans_result_arg)
 * @param[in] arg_len 参数长度
 * @param[in] timeout_ms 超时 (毫秒)
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
static mt_err_t spi_cmd_get_trans_result(struct device *pdev, void *arg, size_t arg_len,
					 uint32_t timeout_ms)
{
	const struct spi_trans_result_arg *tra = (const struct spi_trans_result_arg *)arg;
	struct spi_vfs_client		  *priv;

	if (!pdev || !pdev->ops || !tra || arg_len < sizeof(*tra))
		return MINI_ERR_INVAL;
	priv = container_of(pdev->ops, struct spi_vfs_client, ops);
	return spi_bus_slave_get_trans_result(priv->bus_cli, tra->data, tra->len, tra->trans_len,
					      timeout_ms);
}

static mt_err_t spi_cmd_set_isr_cb(struct device *pdev, void *arg, size_t arg_len,
				   uint32_t timeout_ms)
{
	const struct spi_isr_cb_arg *cb_arg = (const struct spi_isr_cb_arg *)arg;
	struct spi_vfs_client	    *priv;
	struct hal_spi_bus_host	    *host;
	MINI_IGNORE_RESULT(timeout_ms);

	if (!pdev || !pdev->ops || !cb_arg || arg_len < sizeof(*cb_arg))
		return MINI_ERR_INVAL;
	priv = container_of(pdev->ops, struct spi_vfs_client, ops);
	host = spi_bus_get_hal_host(priv->bus_cli);
	return hal_spi_set_isr_callback(host, cb_arg->cb, cb_arg->user);
}

struct hal_spi_bus_host *vfs_spi_get_hal_host(struct device *pdev)
{
	struct spi_vfs_client *priv;
	if (!pdev || !pdev->ops)
		return NULL;
	priv = container_of(pdev->ops, struct spi_vfs_client, ops);
	return spi_bus_get_hal_host(priv->bus_cli);
}

static const struct spi_ioctl_map spi_ioctl_map[SPI_CMD_COUNT] = {
	[SPI_CMD_TRANSFER - SPI_CMD_BASE - 1]	      = { spi_cmd_transfer },
	[SPI_CMD_QUEUE_TX - SPI_CMD_BASE - 1]	      = { spi_cmd_queue_tx },
	[SPI_CMD_GET_TRANS_RESULT - SPI_CMD_BASE - 1] = { spi_cmd_get_trans_result },
	[SPI_CMD_SET_XFER_MODE - SPI_CMD_BASE - 1]    = { spi_cmd_set_xfer_mode },
	[SPI_CMD_GET_XFER_MODE - SPI_CMD_BASE - 1]    = { spi_cmd_get_xfer_mode },
	[SPI_CMD_TRANSFER_ASYNC - SPI_CMD_BASE - 1]   = { spi_cmd_transfer_async },
	[SPI_CMD_ASYNC_WAIT - SPI_CMD_BASE - 1]	      = { spi_cmd_async_wait },
	[SPI_CMD_SET_ISR_CB - SPI_CMD_BASE - 1]	      = { spi_cmd_set_isr_cb },
};

/**
 * @brief SPI Client 设备 ioctl 控制 (命令映射表 O(1) 派发)
 * @param[in] pdev 设备对象指针
 * @param[in] cmd 控制命令
 * @param[in] arg 命令参数指针
 * @param[in] arg_len 参数长度
 * @param[in] timeout_ms 超时 (毫秒)
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
static mt_err_t spi_vfs_ioctl(struct device *pdev, int cmd, void *arg, size_t arg_len,
			      uint32_t timeout_ms)
{
	struct dev_lifecycle *lc;
	int32_t		      offset;
	int		      ret;

	if (!pdev || !pdev->ops)
		return MINI_ERR_INVAL;

	lc = device_lc(pdev);
	if (IS_ERR(lc))
		return PTR_ERR(lc);

	ret = dev_lc_io_begin(lc);
	if (ret != MINI_OK)
		return ret;

	offset = (int32_t)cmd - (int32_t)SPI_CMD_BASE;
	if (offset < 1 || offset > SPI_CMD_COUNT || !spi_ioctl_map[offset - 1].handler)
		ret = MINI_ERR_INVAL;
	else
		ret = spi_ioctl_map[offset - 1].handler(pdev, arg, arg_len, timeout_ms);

	dev_lc_io_end(lc);
	return ret;
}

static const struct file_operations spi_vfs_fops = {
	.open  = spi_vfs_open,
	.close = spi_vfs_close,
	.write = spi_vfs_write,
	.read  = spi_vfs_read,
	.ioctl = spi_vfs_ioctl,
};

/* -------------------------------------------------------------------------- */
/*parse_dts (master/slave 基本相同)*/
/* -------------------------------------------------------------------------- */
/**
 * @brief 解析 SPI Client DTS 属性 (硬件直投值), 填入 hal_spi_device_config
 * @param[in] pdev 设备对象指针
 * @param[in] cfg 配置结构指针
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
static mt_err_t spi_vfs_parse_dts(struct device *pdev, struct hal_spi_device_config *cfg)
{
	int cs_port = 0, cs_pin = 0, cs_clk = 0;
	int mode = 0, freq = 0;

	if (device_get_prop_int(pdev, "cs-port", &cs_port) != MINI_OK ||
	    device_get_prop_int(pdev, "cs-pin", &cs_pin) != MINI_OK ||
	    device_get_prop_int(pdev, "cs-clk", &cs_clk) != MINI_OK ||
	    device_get_prop_int(pdev, "spi-mode", &mode) != MINI_OK ||
	    device_get_prop_int(pdev, "spi-max-frequency", &freq) != MINI_OK)
		return MINI_ERR_INVAL;

	mini_mem_set(cfg, 0, sizeof(*cfg));
	cfg->cs_port	    = (uintptr_t)cs_port;
	cfg->cs_pin	    = (int32_t)cs_pin; /* 允许 -1: 无硬件 CS */
	cfg->cs_clk_periph  = (uint32_t)cs_clk;
	cfg->mode	    = mode;
	cfg->clock_speed_hz = freq;

	/** 扩展字段: DTS 可选, 未定义时取 0。
	 *  transfer_direction/data_width 的 0 即 LL 全双工/8bit;
	 *  nss=0 且有 cs_port 时由 HAL 强制软 NSS。 */
	{
		int transfer_direction = 0, data_width = 0, nss = 0, bit_order = 0;
		int crc_calculation = 0, crc_poly = 0, standard = 0;
		MINI_IGNORE_RESULT(
			device_get_prop_int(pdev, "transfer-direction", &transfer_direction));
		MINI_IGNORE_RESULT(device_get_prop_int(pdev, "data-width", &data_width));
		MINI_IGNORE_RESULT(device_get_prop_int(pdev, "nss", &nss));
		MINI_IGNORE_RESULT(device_get_prop_int(pdev, "bit-order", &bit_order));
		MINI_IGNORE_RESULT(device_get_prop_int(pdev, "crc-calculation", &crc_calculation));
		MINI_IGNORE_RESULT(device_get_prop_int(pdev, "crc-poly", &crc_poly));
		MINI_IGNORE_RESULT(device_get_prop_int(pdev, "standard", &standard));
		cfg->transfer_direction = (uint32_t)transfer_direction;
		cfg->data_width		= (uint32_t)data_width;
		cfg->nss		= (uint32_t)nss;
		cfg->bit_order		= (uint32_t)bit_order;
		cfg->crc_calculation	= (uint32_t)crc_calculation;
		cfg->crc_poly		= (uint32_t)crc_poly;
		cfg->standard		= (uint32_t)standard;
	}

	return MINI_OK;
}

/* -------------------------------------------------------------------------- */
/*spi_vfs_probe (统一 probe: master + slave)*/
/* -------------------------------------------------------------------------- */
/**
 * @brief SPI Client 设备探测: 获取 role, 申请池槽, 解析 DTS, 注册 client, 绑定 fops
 * @param[in] pdev 设备对象指针
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
MINI_WEAK mt_err_t spi_vfs_probe(struct device *pdev)
{
	struct spi_vfs_client *priv;
	struct spi_bus_client *bus_cli;
	struct hal_spi_device_config cfg;
	int		       role;
	int		       pool_idx;
	int		       ret;

	if (!pdev)
		return MINI_ERR_INVAL;

	MINI_IGNORE_RESULT(MINI_TREE_DEVICE_MAGIC_CREATE(spi, pdev));

	role = spi_bus_host_role(pdev);
	if (role != SPI_BUS_ROLE_MASTER && role != SPI_BUS_ROLE_SLAVE) {
		MT_LOG_ERROR(client_tag, "invalid SPI role: %s", device_get_name(pdev));
		return MINI_ERR_INVAL;
	}

	priv = (struct spi_vfs_client *)device_pool_claim(pdev, NULL, &client_pool_ctrl, client_pool,
							   sizeof(client_pool[0]), &pool_idx);
	if (!priv)
		return MINI_ERR_NOMEM;
	priv->pool_idx	= pool_idx;
	priv->role	= role;
	priv->xfer_mode = SPI_XFER_AUTO; /* write/read 默认隐式 */

	ret = spi_vfs_parse_dts(pdev, &cfg);
	if (ret != MINI_OK)
		goto err_pool;

	ret = spi_bus_client_register(pdev, &cfg, &bus_cli);
	if (ret != MINI_OK)
		goto err_pool;

	priv->bus_cli = bus_cli;
	priv->ops     = spi_vfs_fops;
	pdev->ops     = &priv->ops;

	if (device_set_priv(pdev, priv) != MINI_OK) {
		spi_bus_client_unregister(priv->bus_cli);
		ret = MINI_ERR_IO;
		goto err_pool;
	}

	/* clock_speed_hz 为 uint32_t: Xtensa 上 uint32_t == unsigned long, %d 会触发 -Wformat */
	MT_LOG_INFO(client_tag, "probe OK: %s role=%s mode=%d freq=%u", device_get_name(pdev),
		    role == SPI_BUS_ROLE_MASTER ? "master" : "slave", cfg.mode,
		    (unsigned)cfg.clock_speed_hz);
	return MINI_OK;

err_pool:
	pdev->ops = NULL;	       /* 切断 fops, 防 UAF */
	dev_lc_reset(device_lc(pdev)); /* 重置生命周期 */
	MINI_IGNORE_RESULT(mini_slot_release(&client_pool_ctrl, pool_idx));
	return ret;
}

/* -------------------------------------------------------------------------- */
/*spi_vfs_remove (统一 remove: master + slave)*/
/* -------------------------------------------------------------------------- */
/**
 * @brief SPI Client 设备移除: 拒新 IO, 排空已有 IO, 注销 client, 释放池槽
 * @param[in] pdev 设备对象指针
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
static mt_err_t spi_vfs_deinit_cb(struct device *pdev, void *ctx)
{
	struct spi_vfs_client *priv = (struct spi_vfs_client *)ctx;
	(void)pdev;

	spi_bus_client_unregister(priv->bus_cli);
	return MINI_OK;
}

MINI_WEAK mt_err_t spi_vfs_remove(struct device *pdev)
{
	struct spi_vfs_client *priv;

	if (!pdev || !pdev->ops)
		return MINI_ERR_INVAL;

	priv = container_of(pdev->ops, struct spi_vfs_client, ops);
	return device_pool_remove(pdev, &client_pool_ctrl, client_pool,
				  sizeof(struct spi_vfs_client), priv->pool_idx,
				  spi_vfs_deinit_cb);
}
/* -------------------------------------------------------------------------- */
/*Driver Registration*/
/* -------------------------------------------------------------------------- */
DRIVER_REGISTER_WEAK(spi_host_master, "mt-spi-master", vfs_spi_priv_probe_master,
		     vfs_spi_priv_remove)
DRIVER_REGISTER_WEAK(spi_host_slave, "mt-spi-slave", vfs_spi_priv_probe_slave, vfs_spi_priv_remove)
DRIVER_REGISTER_WEAK(spi_vfs_master, "mt-spi-master-client", spi_vfs_probe, spi_vfs_remove)
DRIVER_REGISTER_WEAK(spi_vfs_slave, "mt-spi-slave-client", spi_vfs_probe, spi_vfs_remove)
/* -------------------------------------------------------------------------- */
