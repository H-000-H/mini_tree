/**
 * @file vfs-opa.c
 * @author H-000-H
 * @brief OPA VFS 实现 — probe 一次性完成配置与使能 (open/close=NULL), ioctl 调参
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "vfs-opa.h"

#include "board_define_opa.h"
#include "compiler_compat.h"
#include "dev_lifecycle.h"
#include "device.h"
#include "driver.h"
#include "dt_config_gen.h"
#include "mini_slot.h"
#include "status.h"
#include "system_log.h"

struct vfs_opa_priv {
	struct file_operations ops;	 /**< VFS 操作表 (open/close 为 NULL) */
	struct hal_opa_dev     opa;	 /**< HAL OPA 设备 */
	int		       pool_idx; /**< 池索引 */
};

static struct vfs_opa_priv pool[OPA_VFS_POOL] MINI_ALIGNED(4);
static uint8_t		   used[(OPA_VFS_POOL + 7) / 8] MINI_ALIGNED(4);
static mini_slot_t	   pool_ctrl MINI_ALIGNED(4);
static const char *const   tag = "vfs_opa";

mini_pre_execution(MINI_PRE_EXEC_PRIO_DRIVER_POOL) static void vfs_opa_pool_boot(void)
{
	MINI_IGNORE_RESULT(mini_slot_init(&pool_ctrl, used, OPA_VFS_POOL));
}

static mt_err_t vfs_opa_ioctl(struct device *pdev, int cmd, void *arg, size_t arg_len,
			      uint32_t timeout_ms)
{
	MINI_UNUSED_PARAM(timeout_ms);

	if (!pdev)
		return MINI_ERR_INVAL;

	struct vfs_opa_priv *priv = (struct vfs_opa_priv *)device_get_priv(pdev);
	if (!priv)
		return MINI_ERR_NODEV;

	switch (cmd) {
	case OPA_CMD_SET_GAIN: {
		if (!arg || arg_len < sizeof(uint8_t))
			return MINI_ERR_INVAL;
		return hal_opa_set_gain(&priv->opa, *(const uint8_t *)arg);
	}
	case OPA_CMD_ENABLE: {
		if (!arg || arg_len < sizeof(uint8_t))
			return MINI_ERR_INVAL;
		return hal_opa_enable(&priv->opa, (*(const uint8_t *)arg) != 0U);
	}
	case OPA_CMD_GET_INFO: {
		if (!arg || arg_len < sizeof(struct hal_opa_config))
			return MINI_ERR_INVAL;
		*(struct hal_opa_config *)arg = priv->opa.cfg;
		return MINI_OK;
	}
	default:
		return MINI_ERR_NOTSUPP;
	}
}

/* open/close 留 NULL: probe 后由 board_driver_probe_all 自动推进到 RUNNING */
static const struct file_operations opa_fops = {
	.init  = NULL,
	.open  = NULL,
	.close = NULL,
	.write = NULL,
	.read  = NULL,
	.ioctl = vfs_opa_ioctl,
};

static mt_err_t vfs_opa_parse_dts(struct device *pdev, struct hal_opa_config *cfg)
{
	static const struct device_int_prop_desc opa_props[] = {
		{ "instance", offsetof(struct hal_opa_config, instance),
		  sizeof(((struct hal_opa_config *)0)->instance), 1U },
		{ "mode", offsetof(struct hal_opa_config, mode),
		  sizeof(((struct hal_opa_config *)0)->mode), 0U },
		{ "pga-gain", offsetof(struct hal_opa_config, pga_gain),
		  sizeof(((struct hal_opa_config *)0)->pga_gain), 0U },
		{ "pos-input", offsetof(struct hal_opa_config, pos_input),
		  sizeof(((struct hal_opa_config *)0)->pos_input), 0U },
		{ "neg-input", offsetof(struct hal_opa_config, neg_input),
		  sizeof(((struct hal_opa_config *)0)->neg_input), 0U },
		{ "flags", offsetof(struct hal_opa_config, flags),
		  sizeof(((struct hal_opa_config *)0)->flags), 0U },
	};

	mini_mem_set(cfg, 0, sizeof(*cfg));
	cfg->pga_gain = 1U;
	if (device_read_int_props(pdev, opa_props, sizeof(opa_props) / sizeof(opa_props[0]), cfg) !=
		    MINI_OK ||
	    cfg->pga_gain == 0U)
		return MINI_ERR_INVAL;

	return MINI_OK;
}

MINI_WEAK mt_err_t vfs_opa_probe(struct device *pdev)
{
	struct vfs_opa_priv  *priv;
	struct hal_opa_config cfg;
	int		      idx, ret;

	priv = (struct vfs_opa_priv *)device_pool_claim(pdev, MINI_TREE_DEVICE_MAGIC_OF(opa),
						       &pool_ctrl, pool, sizeof(pool[0]), &idx);
	if (!priv)
		return pdev ? MINI_ERR_NOMEM : MINI_ERR_INVAL;
	priv->pool_idx = idx;

	ret = vfs_opa_parse_dts(pdev, &cfg);
	if (ret != MINI_OK)
		goto err;

	ret = hal_opa_init(&priv->opa, &cfg);
	if (ret != MINI_OK)
		goto err;

	ret = hal_opa_enable(&priv->opa, true);
	if (ret != MINI_OK) {
		MINI_IGNORE_RESULT(hal_opa_deinit(&priv->opa));
		goto err;
	}

	priv->ops  = opa_fops;
	pdev->ops  = &priv->ops;
	device_set_priv(pdev, priv);
	return MINI_OK;

err:
	MINI_IGNORE_RESULT(mini_slot_release(&pool_ctrl, idx));
	return ret;
}

MINI_WEAK mt_err_t vfs_opa_remove(struct device *pdev)
{
	if (!pdev)
		return MINI_ERR_INVAL;

	struct vfs_opa_priv *priv = (struct vfs_opa_priv *)device_get_priv(pdev);
	if (!priv)
		return MINI_ERR_NODEV;

	if (priv->opa.enabled)
		MINI_IGNORE_RESULT(hal_opa_enable(&priv->opa, false));
	MINI_IGNORE_RESULT(hal_opa_deinit(&priv->opa));

	device_set_priv(pdev, NULL);
	pdev->ops = NULL;
	MINI_IGNORE_RESULT(mini_slot_release(&pool_ctrl, priv->pool_idx));
	MT_DRV_LOG_INFO(tag, "removed '%s'", device_get_name(pdev));
	return MINI_OK;
}

DRIVER_REGISTER_WEAK(vfs_opa, "mt-opa", vfs_opa_probe, vfs_opa_remove)
