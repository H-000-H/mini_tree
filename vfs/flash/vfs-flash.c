/**
 * @file vfs-flash.c
 * @author H-000-H
 * @brief Flash VFS 实现 — open/close 引用计数 + read/write 顺序读写 + ioctl 随机擦写/查信息
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "vfs-flash.h"

#include "board_define_flash.h"
#include "compiler_compat.h"
#include "dev_lifecycle.h"
#include "device.h"
#include "driver.h"
#include "dt_config_gen.h"
#include "mini_slot.h"
#include "status.h"
#include "system_log.h"

struct vfs_flash_priv {
	struct file_operations ops;	 /**< VFS 操作表 */
	struct hal_flash_dev   flash;	 /**< HAL Flash 设备 */
	uint32_t	       cursor;	 /**< 顺序 read/write 游标 */
	int		       pool_idx; /**< 池索引 */
};

static struct vfs_flash_priv pool[FLASH_VFS_POOL] MINI_ALIGNED(4);
static uint8_t		     used[FLASH_VFS_POOL] MINI_ALIGNED(4);
static mini_slot_t	     pool_ctrl MINI_ALIGNED(4);
static const char *const     tag = "vfs_flash";

mini_pre_execution(MINI_PRE_EXEC_PRIO_DRIVER_POOL) static void vfs_flash_pool_boot(void)
{
	MINI_IGNORE_RESULT(mini_slot_init(&pool_ctrl, used, FLASH_VFS_POOL));
}

static bool flash_range_valid(uint32_t total, uint32_t offset, size_t len)
{
	if (offset > total)
		return false;
	return len <= (size_t)(total - offset);
}

static mt_err_t vfs_flash_open(struct device *pdev, uint32_t flags)
{
	struct vfs_flash_priv *priv;
	struct dev_lifecycle  *lc;
	int		       first, ret;

	MINI_IGNORE_RESULT(flags);
	if (!pdev || !pdev->ops)
		return MINI_ERR_INVAL;

	priv = container_of(pdev->ops, struct vfs_flash_priv, ops);
	lc   = device_lc(pdev);
	if (IS_ERR(lc))
		return PTR_ERR(lc);

	first = dev_lc_open_begin(lc);
	if (first < 0)
		return first;

	ret = MINI_OK;
	if (first == 1) {
		ret = hal_flash_open(&priv->flash);
		if (ret != MINI_OK)
			dev_lc_open_abort(lc);
		else
			priv->cursor = 0U;
	}
	if (ret == MINI_OK)
		dev_lc_open_end(lc);
	return ret;
}

static mt_err_t vfs_flash_close(struct device *pdev)
{
	struct vfs_flash_priv *priv;
	struct dev_lifecycle  *lc;
	int		       last;

	if (!pdev || !pdev->ops)
		return MINI_ERR_INVAL;

	priv = container_of(pdev->ops, struct vfs_flash_priv, ops);
	lc   = device_lc(pdev);
	if (IS_ERR(lc))
		return PTR_ERR(lc);

	last = dev_lc_close_begin(lc);
	if (last < 0)
		return last;

	if (last == 1)
		MINI_IGNORE_RESULT(hal_flash_close(&priv->flash));

	dev_lc_close_end(lc);
	return MINI_OK;
}

static int vfs_flash_read(struct device *pdev, void *buffer, size_t len, uint32_t timeout_ms)
{
	struct vfs_flash_priv *priv;
	struct dev_lifecycle  *lc;
	mt_err_t	       ret;

	MINI_IGNORE_RESULT(timeout_ms);
	if (!pdev || !pdev->ops || !buffer || len == 0U)
		return MINI_ERR_INVAL;

	priv = container_of(pdev->ops, struct vfs_flash_priv, ops);
	lc   = device_lc(pdev);
	if (IS_ERR(lc))
		return PTR_ERR(lc);

	ret = dev_lc_io_begin(lc);
	if (ret != MINI_OK)
		return ret;

	if (!flash_range_valid(priv->flash.cfg.size, priv->cursor, len)) {
		dev_lc_io_end(lc);
		return MINI_ERR_INVAL;
	}

	ret = hal_flash_read(&priv->flash, priv->cursor, buffer, len);
	if (ret == MINI_OK)
		priv->cursor += (uint32_t)len;

	dev_lc_io_end(lc);
	return (ret == MINI_OK) ? (int)len : ret;
}

static int vfs_flash_write(struct device *pdev, const void *buffer, size_t len, uint32_t timeout_ms)
{
	struct vfs_flash_priv *priv;
	struct dev_lifecycle  *lc;
	mt_err_t	       ret;

	MINI_IGNORE_RESULT(timeout_ms);
	if (!pdev || !pdev->ops || !buffer || len == 0U)
		return MINI_ERR_INVAL;

	priv = container_of(pdev->ops, struct vfs_flash_priv, ops);
	lc   = device_lc(pdev);
	if (IS_ERR(lc))
		return PTR_ERR(lc);

	ret = dev_lc_io_begin(lc);
	if (ret != MINI_OK)
		return ret;

	if (!flash_range_valid(priv->flash.cfg.size, priv->cursor, len)) {
		dev_lc_io_end(lc);
		return MINI_ERR_INVAL;
	}

	ret = hal_flash_write(&priv->flash, priv->cursor, buffer, len);
	if (ret == MINI_OK)
		priv->cursor += (uint32_t)len;

	dev_lc_io_end(lc);
	return (ret == MINI_OK) ? (int)len : ret;
}

typedef mt_err_t (*flash_cmd_handler_t)(struct vfs_flash_priv *priv, void *arg, size_t arg_len);

static mt_err_t flash_cmd_read(struct vfs_flash_priv *priv, void *arg, size_t arg_len)
{
	const struct vfs_flash_rw_arg *rw = (const struct vfs_flash_rw_arg *)arg;
	if (!rw || arg_len < sizeof(*rw) || !rw->buf)
		return MINI_ERR_INVAL;
	if (!flash_range_valid(priv->flash.cfg.size, rw->offset, rw->len))
		return MINI_ERR_INVAL;
	return hal_flash_read(&priv->flash, rw->offset, rw->buf, rw->len);
}

static mt_err_t flash_cmd_write(struct vfs_flash_priv *priv, void *arg, size_t arg_len)
{
	const struct vfs_flash_rw_arg *rw = (const struct vfs_flash_rw_arg *)arg;
	if (!rw || arg_len < sizeof(*rw) || !rw->buf)
		return MINI_ERR_INVAL;
	if (!flash_range_valid(priv->flash.cfg.size, rw->offset, rw->len))
		return MINI_ERR_INVAL;
	return hal_flash_write(&priv->flash, rw->offset, rw->buf, rw->len);
}

static mt_err_t flash_cmd_erase(struct vfs_flash_priv *priv, void *arg, size_t arg_len)
{
	const struct vfs_flash_erase_arg *er = (const struct vfs_flash_erase_arg *)arg;
	if (!er || arg_len < sizeof(*er) || er->len == 0U)
		return MINI_ERR_INVAL;
	if (!flash_range_valid(priv->flash.cfg.size, er->offset, er->len))
		return MINI_ERR_INVAL;
	return hal_flash_erase(&priv->flash, er->offset, er->len);
}

static mt_err_t flash_cmd_get_info(struct vfs_flash_priv *priv, void *arg, size_t arg_len)
{
	struct hal_flash_config *info = (struct hal_flash_config *)arg;
	if (!info || arg_len < sizeof(*info))
		return MINI_ERR_INVAL;
	return hal_flash_get_info(&priv->flash, info);
}

static mt_err_t flash_cmd_seek(struct vfs_flash_priv *priv, void *arg, size_t arg_len)
{
	const uint32_t *pos = (const uint32_t *)arg;
	if (!pos || arg_len < sizeof(*pos) || *pos > priv->flash.cfg.size)
		return MINI_ERR_INVAL;
	priv->cursor = *pos;
	return MINI_OK;
}

static const flash_cmd_handler_t flash_ioctl[FLASH_CMD_COUNT] = {
	[FLASH_CMD_READ - FLASH_CMD_BASE - 1]	  = flash_cmd_read,
	[FLASH_CMD_WRITE - FLASH_CMD_BASE - 1]	  = flash_cmd_write,
	[FLASH_CMD_ERASE - FLASH_CMD_BASE - 1]	  = flash_cmd_erase,
	[FLASH_CMD_GET_INFO - FLASH_CMD_BASE - 1] = flash_cmd_get_info,
	[FLASH_CMD_SEEK - FLASH_CMD_BASE - 1]	  = flash_cmd_seek,
};

static mt_err_t vfs_flash_ioctl(struct device *pdev, int cmd, void *arg, size_t arg_len,
				uint32_t timeout_ms)
{
	struct vfs_flash_priv *priv;
	struct dev_lifecycle  *lc;
	int32_t		       off;
	int		       ret;

	MINI_IGNORE_RESULT(timeout_ms);
	if (!pdev || !pdev->ops)
		return MINI_ERR_INVAL;

	priv = container_of(pdev->ops, struct vfs_flash_priv, ops);
	lc   = device_lc(pdev);
	if (IS_ERR(lc))
		return PTR_ERR(lc);

	ret = dev_lc_io_begin(lc);
	if (ret != MINI_OK)
		return ret;

	off = (int32_t)cmd - (int32_t)FLASH_CMD_BASE;
	if (off < 1 || off > FLASH_CMD_COUNT || !flash_ioctl[off - 1])
		ret = MINI_ERR_INVAL;
	else
		ret = flash_ioctl[off - 1](priv, arg, arg_len);

	dev_lc_io_end(lc);
	return ret;
}

static const struct file_operations flash_fops = {
	.open  = vfs_flash_open,
	.close = vfs_flash_close,
	.read  = vfs_flash_read,
	.write = vfs_flash_write,
	.ioctl = vfs_flash_ioctl,
};

static mt_err_t vfs_flash_parse_dts(struct device *pdev, struct hal_flash_config *cfg)
{
	static const struct device_int_prop_desc flash_props[] = {
		{ "base-addr", offsetof(struct hal_flash_config, base_addr),
		  sizeof(((struct hal_flash_config *)0)->base_addr), 1U },
		{ "size", offsetof(struct hal_flash_config, size),
		  sizeof(((struct hal_flash_config *)0)->size), 1U },
		{ "erase-size", offsetof(struct hal_flash_config, erase_size),
		  sizeof(((struct hal_flash_config *)0)->erase_size), 0U },
		{ "write-align", offsetof(struct hal_flash_config, write_align),
		  sizeof(((struct hal_flash_config *)0)->write_align), 0U },
		{ "flags", offsetof(struct hal_flash_config, flags),
		  sizeof(((struct hal_flash_config *)0)->flags), 0U },
	};

	mini_mem_set(cfg, 0, sizeof(*cfg));
	cfg->erase_size	 = 4096U;
	cfg->write_align = 4U;

	if (device_read_int_props(pdev, flash_props, sizeof(flash_props) / sizeof(flash_props[0]),
				  cfg) != MINI_OK)
		return MINI_ERR_INVAL;
	if ((int)cfg->size <= 0 || (int)cfg->erase_size <= 0 || (int)cfg->write_align <= 0)
		return MINI_ERR_INVAL;

	return MINI_OK;
}

MINI_WEAK mt_err_t vfs_flash_probe(struct device *pdev)
{
	struct vfs_flash_priv  *priv;
	struct hal_flash_config cfg;
	int			idx, ret;

	priv = (struct vfs_flash_priv *)device_pool_claim(pdev, MINI_TREE_DEVICE_MAGIC_OF(flash),
							 &pool_ctrl, pool, sizeof(pool[0]), &idx);
	if (!priv)
		return pdev ? MINI_ERR_NOMEM : MINI_ERR_INVAL;
	priv->pool_idx = idx;

	ret = vfs_flash_parse_dts(pdev, &cfg);
	if (ret != MINI_OK)
		goto err;

	ret = hal_flash_init(&priv->flash, &cfg);
	if (ret != MINI_OK)
		goto err;

	priv->ops = flash_fops;
	pdev->ops = &priv->ops;
	device_lc_bind(pdev);
	if (device_set_priv(pdev, priv) != MINI_OK) {
		ret = MINI_ERR_IO;
		goto err_hal;
	}

	MT_LOG_INFO(tag, "probe OK: %s", device_get_name(pdev));
	return MINI_OK;

err_hal:
	MINI_IGNORE_RESULT(hal_flash_deinit(&priv->flash));
err:
	MINI_IGNORE_RESULT(mini_slot_release(&pool_ctrl, idx));
	return ret;
}

static mt_err_t vfs_flash_deinit_cb(struct device *pdev, void *ctx)
{
	struct vfs_flash_priv *priv = (struct vfs_flash_priv *)ctx;
	(void)pdev;

	MINI_IGNORE_RESULT(hal_flash_deinit(&priv->flash));
	return MINI_OK;
}

MINI_WEAK mt_err_t vfs_flash_remove(struct device *pdev)
{
	struct vfs_flash_priv *priv;

	if (!pdev)
		return MINI_ERR_INVAL;

	priv = (struct vfs_flash_priv *)device_get_priv(pdev);
	if (IS_ERR(priv))
		return PTR_ERR(priv);

	return device_pool_remove(pdev, &pool_ctrl, pool, sizeof(struct vfs_flash_priv),
				  priv->pool_idx, vfs_flash_deinit_cb);
}

DRIVER_REGISTER_WEAK(vfs_flash, "mt-flash", vfs_flash_probe, vfs_flash_remove)
