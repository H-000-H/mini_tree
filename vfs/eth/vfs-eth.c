/**
 * @file vfs-eth.c
 * @author H-000-H
 * @brief Ethernet VFS 实现 — 封装 hal_eth 为标准 device (read/write 帧 + ioctl 链路/MAC)
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "vfs-eth.h"

#include "board_define_eth.h"
#include "compiler_compat.h"
#include "dev_lifecycle.h"
#include "device.h"
#include "driver.h"
#include "dt_config_gen.h"
#include "mini_slot.h"
#include "status.h"
#include "system_log.h"

struct vfs_eth_priv {
	struct file_operations ops;	 /**< VFS 操作表 */
	struct hal_eth_dev     eth;	 /**< HAL Ethernet 设备 */
	int		       pool_idx; /**< 池索引 */
};

static struct vfs_eth_priv pool[ETH_VFS_POOL] MINI_ALIGNED(4);
static uint8_t		   used[(ETH_VFS_POOL + 7) / 8] MINI_ALIGNED(4);
static mini_slot_t	   pool_ctrl MINI_ALIGNED(4);
static const char *const   tag = "vfs_eth";

mini_pre_execution(MINI_PRE_EXEC_PRIO_DRIVER_POOL) static void vfs_eth_pool_boot(void)
{
	MINI_IGNORE_RESULT(mini_slot_init(&pool_ctrl, used, ETH_VFS_POOL));
}

static mt_err_t vfs_eth_open(struct device *pdev, uint32_t flags)
{
	MINI_UNUSED_PARAM(flags);

	if (!pdev)
		return MINI_ERR_INVAL;

	struct vfs_eth_priv *priv = (struct vfs_eth_priv *)device_get_priv(pdev);
	if (IS_ERR_OR_NULL(priv))
		return IS_ERR(priv) ? PTR_ERR(priv) : MINI_ERR_NODEV;

	struct dev_lifecycle *lc = device_lc(pdev);
	if (IS_ERR(lc))
		return PTR_ERR(lc);
	mt_err_t first = dev_lc_open_begin(lc);
	if (first < 0)
		return first;

	mt_err_t ret = MINI_OK;
	if (first == 1) {
		ret = hal_eth_open(&priv->eth);
		if (ret != MINI_OK) {
			dev_lc_open_abort(lc);
			return ret;
		}
	}

	dev_lc_open_end(lc);
	return MINI_OK;
}

static mt_err_t vfs_eth_close(struct device *pdev)
{
	if (!pdev)
		return MINI_ERR_INVAL;

	struct vfs_eth_priv *priv = (struct vfs_eth_priv *)device_get_priv(pdev);
	if (IS_ERR_OR_NULL(priv))
		return IS_ERR(priv) ? PTR_ERR(priv) : MINI_ERR_NODEV;

	struct dev_lifecycle *lc = device_lc(pdev);
	if (IS_ERR(lc))
		return PTR_ERR(lc);
	mt_err_t last = dev_lc_close_begin(lc);
	if (last < 0)
		return last;

	if (last == 1)
		MINI_IGNORE_RESULT(hal_eth_close(&priv->eth));

	dev_lc_close_end(lc);
	return MINI_OK;
}

static int vfs_eth_read(struct device *pdev, void *buffer, size_t len, uint32_t timeout_ms)
{
	MINI_UNUSED_PARAM(timeout_ms);

	if (!pdev || !buffer || len == 0U)
		return MINI_ERR_INVAL;

	struct vfs_eth_priv *priv = (struct vfs_eth_priv *)device_get_priv(pdev);
	if (IS_ERR_OR_NULL(priv))
		return IS_ERR(priv) ? PTR_ERR(priv) : MINI_ERR_NODEV;

	struct dev_lifecycle *lc = device_lc(pdev);
	if (IS_ERR(lc) || dev_lc_io_begin(lc) != MINI_OK)
		return MINI_ERR_NODEV;

	size_t	 got = 0U;
	mt_err_t ret = hal_eth_recv_frame(&priv->eth, buffer, len, &got);
	dev_lc_io_end(lc);

	if (ret != MINI_OK)
		return ret;
	return (int)got;
}

static int vfs_eth_write(struct device *pdev, const void *buffer, size_t len, uint32_t timeout_ms)
{
	MINI_UNUSED_PARAM(timeout_ms);

	if (!pdev || !buffer || len == 0U)
		return MINI_ERR_INVAL;

	struct vfs_eth_priv *priv = (struct vfs_eth_priv *)device_get_priv(pdev);
	if (IS_ERR_OR_NULL(priv))
		return IS_ERR(priv) ? PTR_ERR(priv) : MINI_ERR_NODEV;

	struct dev_lifecycle *lc = device_lc(pdev);
	if (IS_ERR(lc) || dev_lc_io_begin(lc) != MINI_OK)
		return MINI_ERR_NODEV;

	mt_err_t ret = hal_eth_send_frame(&priv->eth, buffer, len);
	dev_lc_io_end(lc);

	if (ret != MINI_OK)
		return ret;
	return (int)len;
}

static mt_err_t vfs_eth_ioctl(struct device *pdev, int cmd, void *arg, size_t arg_len,
			      uint32_t timeout_ms)
{
	MINI_UNUSED_PARAM(timeout_ms);

	if (!pdev)
		return MINI_ERR_INVAL;

	struct vfs_eth_priv *priv = (struct vfs_eth_priv *)device_get_priv(pdev);
	if (IS_ERR_OR_NULL(priv))
		return IS_ERR(priv) ? PTR_ERR(priv) : MINI_ERR_NODEV;

	switch (cmd) {
	case ETH_CMD_GET_MAC:
		if (!arg || arg_len < HAL_ETH_MAC_LEN)
			return MINI_ERR_INVAL;
		return hal_eth_get_mac(&priv->eth, (uint8_t *)arg);
	case ETH_CMD_GET_LINK:
		if (!arg || arg_len < sizeof(struct hal_eth_link_info))
			return MINI_ERR_INVAL;
		return hal_eth_get_link(&priv->eth, (struct hal_eth_link_info *)arg);
	case ETH_CMD_GET_INFO:
		if (!arg || arg_len < sizeof(struct hal_eth_config))
			return MINI_ERR_INVAL;
		*(struct hal_eth_config *)arg = priv->eth.cfg;
		return MINI_OK;
	case ETH_CMD_SET_RX_CB: {
		if (!arg || arg_len < sizeof(struct vfs_eth_rx_cb_arg))
			return MINI_ERR_INVAL;
		const struct vfs_eth_rx_cb_arg *rx_arg = (const struct vfs_eth_rx_cb_arg *)arg;
		return hal_eth_set_rx_callback(&priv->eth, rx_arg->cb, rx_arg->ctx);
	}
	case ETH_CMD_IRQ_ENABLE:
		return hal_eth_irq_enable(&priv->eth, true);
	case ETH_CMD_IRQ_DISABLE:
		return hal_eth_irq_enable(&priv->eth, false);
	default:
		return MINI_ERR_NOTSUPP;
	}
}

struct hal_eth_dev *vfs_eth_get_hal_dev(struct device *pdev)
{
	if (!pdev || !pdev->ops)
		return NULL;
	return &container_of(pdev->ops, struct vfs_eth_priv, ops)->eth;
}

static const struct file_operations eth_fops = {
	.open  = vfs_eth_open,
	.close = vfs_eth_close,
	.read  = vfs_eth_read,
	.write = vfs_eth_write,
	.ioctl = vfs_eth_ioctl,
};

static mt_err_t vfs_eth_parse_dts(struct device *pdev, struct hal_eth_config *cfg)
{
	int value = 0;

	mini_mem_set(cfg, 0, sizeof(*cfg));
	if (device_get_prop_int(pdev, "eth-base", &value) != MINI_OK || value == 0)
		return MINI_ERR_INVAL;
	cfg->base_addr = (uintptr_t)(uint32_t)value;

	value = 0;
	MINI_IGNORE_RESULT(device_get_prop_int(pdev, "eth-clk", &value));
	cfg->clk_reg = (uintptr_t)(uint32_t)value;

	value = 0;
	MINI_IGNORE_RESULT(device_get_prop_int(pdev, "phy-addr", &value));
	cfg->phy_addr = (uint8_t)value;

	value = 0;
	MINI_IGNORE_RESULT(device_get_prop_int(pdev, "phy-mode", &value));
	cfg->mode = (uint8_t)value;

	value = (int)HAL_ETH_DEFAULT_MTU;
	MINI_IGNORE_RESULT(device_get_prop_int(pdev, "mtu", &value));
	if (value <= 64 || value > 2048)
		return MINI_ERR_INVAL;
	cfg->mtu = (uint16_t)value;

	value = 0;
	MINI_IGNORE_RESULT(device_get_prop_int(pdev, "flags", &value));
	cfg->flags = (uint32_t)value;

	value = -1;
	MINI_IGNORE_RESULT(device_get_prop_int(pdev, "irqn", &value));
	cfg->irqn = (int32_t)value;

	value = 0;
	MINI_IGNORE_RESULT(device_get_prop_int(pdev, "irq-priority", &value));
	cfg->irq_priority = (uint32_t)value;

	/* 默认本地管理单播 MAC: 02:00:00:00:00:10, DTS 可通过 mac-addr 数组覆盖 */
	cfg->mac[0] = 0x02U;
	cfg->mac[5] = 0x10U;
	int mac_elems[HAL_ETH_MAC_LEN];
	if (device_get_prop_int_array(pdev, "mac-addr", mac_elems, (int)HAL_ETH_MAC_LEN) ==
	    (int)HAL_ETH_MAC_LEN) {
		for (size_t i = 0U; i < HAL_ETH_MAC_LEN; i++)
			cfg->mac[i] = (uint8_t)mac_elems[i];
	}

	return MINI_OK;
}

MINI_WEAK mt_err_t vfs_eth_probe(struct device *pdev)
{
	struct vfs_eth_priv  *priv;
	struct hal_eth_config cfg;
	int		      idx, ret;

	if (!pdev)
		return MINI_ERR_INVAL;

	MINI_IGNORE_RESULT(MINI_TREE_DEVICE_MAGIC_CREATE(eth, pdev));

	idx = mini_slot_claim(&pool_ctrl);
	if (idx < 0)
		return MINI_ERR_NOMEM;

	priv = &pool[idx];
	mini_mem_set(priv, 0, sizeof(*priv));
	priv->pool_idx = idx;

	ret = vfs_eth_parse_dts(pdev, &cfg);
	if (ret != MINI_OK)
		goto err;

	ret = hal_eth_init(&priv->eth, &cfg);
	if (ret != MINI_OK)
		goto err;

	priv->ops = eth_fops;
	pdev->ops = &priv->ops;
	device_set_priv(pdev, priv);
	return MINI_OK;

err:
	MINI_IGNORE_RESULT(mini_slot_release(&pool_ctrl, idx));
	return ret;
}

MINI_WEAK mt_err_t vfs_eth_remove(struct device *pdev)
{
	if (!pdev)
		return MINI_ERR_INVAL;

	struct vfs_eth_priv *priv = (struct vfs_eth_priv *)device_get_priv(pdev);
	if (IS_ERR_OR_NULL(priv))
		return IS_ERR(priv) ? PTR_ERR(priv) : MINI_ERR_NODEV;

	struct dev_lifecycle *lc = device_lc(pdev);
	if (IS_ERR(lc))
		return PTR_ERR(lc);

	int idx = priv->pool_idx;
	dev_lc_remove_start(lc);
	device_ops_unregister(pdev);
	if (dev_lc_remove_drain(lc, MINI_WAIT_FOREVER) != MINI_OK) {
		dev_lc_remove_finish(lc);
		return MINI_ERR_IO;
	}

	if (priv->eth.is_open)
		MINI_IGNORE_RESULT(hal_eth_close(&priv->eth));
	MINI_IGNORE_RESULT(hal_eth_deinit(&priv->eth));

	mini_mem_set(priv, 0, sizeof(*priv));
	MINI_IGNORE_RESULT(mini_slot_release(&pool_ctrl, idx));
	dev_lc_remove_finish(lc);
	MT_DRV_LOG_INFO(tag, "removed '%s'", device_get_name(pdev));
	return MINI_OK;
}

DRIVER_REGISTER_WEAK(vfs_eth, "mt-eth", vfs_eth_probe, vfs_eth_remove)
