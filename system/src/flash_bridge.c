/**
 * @file flash_bridge.c
 * @author H-000-H
 * @brief Flash VFS 到 mini-log / mini-ota 的薄转发实现
 * @note  所有擦写读均经由 device_open/close + device_ioctl(FLASH_CMD_*)，
 *        复用 vfs-flash 的互斥锁、生命周期计数与 hal_flash 移植层。
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "flash_bridge.h"

#include "config.h"
#include "device.h"
#include "vfs-flash.h"

#define FLASH_BRIDGE_IOCTL_TIMEOUT_MS 0U

/* -------------------------------------------------------------------------- */
/* mini-log 转发层                                                            */
/* -------------------------------------------------------------------------- */
#include "log.h"

#if defined(MINI_LOG_USE_FLASH) && MINI_LOG_USE_FLASH

static struct device *g_log_flash_dev = NULL;

static int log_flash_open(uint32_t sector_start, size_t sector_size, uint16_t sector_count)
{
	MINI_UNUSED_PARAM(sector_start);
	MINI_UNUSED_PARAM(sector_size);
	MINI_UNUSED_PARAM(sector_count);

	if (!g_log_flash_dev)
		return MINI_LOG_ERR_NOT_INIT;

	return device_open(g_log_flash_dev, 0U) == MINI_OK ? MINI_LOG_OK : MINI_LOG_ERR_FLASH_OPEN;
}

static void log_flash_close(void)
{
	if (g_log_flash_dev)
		MINI_IGNORE_RESULT(device_close(g_log_flash_dev));
}

static int log_flash_erase(size_t offset, size_t len)
{
	if (!g_log_flash_dev)
		return MINI_LOG_ERR_NOT_INIT;

	struct vfs_flash_erase_arg arg = {
		.offset = (uint32_t)offset,
		.len	= len,
	};
	return device_ioctl(g_log_flash_dev, FLASH_CMD_ERASE, &arg, sizeof(arg),
			    FLASH_BRIDGE_IOCTL_TIMEOUT_MS) == MINI_OK
		       ? MINI_LOG_OK
		       : MINI_LOG_ERR_FLASH_ERASE;
}

static int log_flash_write(size_t offset, const uint8_t *data, size_t len)
{
	if (!g_log_flash_dev || !data)
		return MINI_LOG_ERR_PARAM;

	struct vfs_flash_rw_arg arg = {
		.offset = (uint32_t)offset,
		.buf	= (void *)data,
		.len	= len,
	};
	return device_ioctl(g_log_flash_dev, FLASH_CMD_WRITE, &arg, sizeof(arg),
			    FLASH_BRIDGE_IOCTL_TIMEOUT_MS) == MINI_OK
		       ? MINI_LOG_OK
		       : MINI_LOG_ERR_FLASH_WRITE;
}

static int log_flash_read(size_t offset, uint8_t *buf, size_t len)
{
	if (!g_log_flash_dev || !buf)
		return MINI_LOG_ERR_PARAM;

	struct vfs_flash_rw_arg arg = {
		.offset = (uint32_t)offset,
		.buf	= buf,
		.len	= len,
	};
	return device_ioctl(g_log_flash_dev, FLASH_CMD_READ, &arg, sizeof(arg),
			    FLASH_BRIDGE_IOCTL_TIMEOUT_MS) == MINI_OK
		       ? MINI_LOG_OK
		       : MINI_LOG_ERR_FLASH_READ;
}

static const mini_log_flash_ops_t g_log_flash_ops = {
	.open  = log_flash_open,
	.close = log_flash_close,
	.erase = log_flash_erase,
	.write = log_flash_write,
	.read  = log_flash_read,
};

mt_err_t mini_log_flash_bind_dev(struct device *flash_dev)
{
	if (!flash_dev)
		return MINI_ERR_INVAL;

	mt_err_t ret = device_open(flash_dev, 0U);
	if (ret != MINI_OK)
		return ret;

	struct hal_flash_config cfg;
	ret = device_ioctl(flash_dev, FLASH_CMD_GET_INFO, &cfg, sizeof(cfg),
			   FLASH_BRIDGE_IOCTL_TIMEOUT_MS);
	MINI_IGNORE_RESULT(device_close(flash_dev));
	if (ret != MINI_OK)
		return ret;

	if (cfg.size == 0U || cfg.erase_size == 0U)
		return MINI_ERR_INVAL;

	g_log_flash_dev = flash_dev;

	mini_log_flash_info_t info = {
		.base_addr   = (uint32_t)cfg.base_addr,
		.total_size  = cfg.size,
		.sector_size = cfg.erase_size,
		.write_gran  = cfg.write_align,
	};
	if (mini_log_flash_register_cxt(&g_log_flash_ops, &info) != MINI_LOG_OK) {
		g_log_flash_dev = NULL;
		return MINI_ERR_INVAL;
	}

	return MINI_OK;
}

#else

mt_err_t mini_log_flash_bind_dev(struct device *flash_dev)
{
	MINI_UNUSED_PARAM(flash_dev);
	return MINI_ERR_NOTSUPP;
}

#endif /* MINI_LOG_USE_FLASH */

/* -------------------------------------------------------------------------- */
/* mini-ota 转发层                                                            */
/* -------------------------------------------------------------------------- */
#if defined(CONFIG_MINI_OTA) && CONFIG_MINI_OTA

#include "err.h"
#include "flash.h"

#define OTA_FLASH_SLOT_COUNT 4U

static struct device *g_ota_devs[OTA_FLASH_SLOT_COUNT]	     = { NULL };
static flash_area_t   g_ota_areas[OTA_FLASH_SLOT_COUNT]	     = { { 0 } };
static uint32_t	      g_ota_erase_sizes[OTA_FLASH_SLOT_COUNT] = { 0U };

static int ota_slot_index(uint32_t fa_id)
{
	switch (fa_id) {
	case FLASH_AREA_ID_IMAGE_0:
		return 0;
	case FLASH_AREA_ID_IMAGE_1:
		return 1;
	case FLASH_AREA_ID_BOOTLOADER:
		return 2;
	case FLASH_AREA_ID_STATE:
		return 3;
	default:
		return -1;
	}
}

static struct device *ota_area_dev(const flash_area_t *area, int *out_idx)
{
	if (!area)
		return NULL;
	int idx = ota_slot_index(area->fa_id);
	if (idx < 0)
		return NULL;
	if (out_idx)
		*out_idx = idx;
	return g_ota_devs[idx];
}

static int ota_flash_open(uint32_t fa_id, const flash_area_t **area)
{
	if (!area)
		return ERR_ARG;

	int idx = ota_slot_index(fa_id);
	if (idx < 0 || !g_ota_devs[idx])
		return ERR_NOT_SUPPORTED;

	struct device *pdev = g_ota_devs[idx];
	if (device_open(pdev, 0U) != MINI_OK)
		return ERR_OTA_HW;

	struct hal_flash_config cfg;
	if (device_ioctl(pdev, FLASH_CMD_GET_INFO, &cfg, sizeof(cfg),
			 FLASH_BRIDGE_IOCTL_TIMEOUT_MS) != MINI_OK)
		return ERR_OTA_HW;

	if (cfg.size == 0U || cfg.erase_size == 0U)
		return ERR_OTA_HW;

	g_ota_areas[idx].fa_id	      = fa_id;
	g_ota_areas[idx].fa_device_id = 0U;
	g_ota_areas[idx].fa_offset    = (uint32_t)cfg.base_addr;
	g_ota_areas[idx].fa_size      = cfg.size;
	g_ota_erase_sizes[idx]	      = cfg.erase_size;

	*area = &g_ota_areas[idx];
	return ERR_OK;
}

static int ota_flash_erase(const flash_area_t *area, uint32_t off, uint32_t len)
{
	int	       idx  = -1;
	struct device *pdev = ota_area_dev(area, &idx);
	if (!pdev)
		return ERR_ARG;
	if (len == 0U)
		return ERR_OK;

	uint32_t erase_size = g_ota_erase_sizes[idx];
	if (erase_size == 0U || off >= area->fa_size || len > (area->fa_size - off))
		return ERR_ARG;

	/* bootutil 契约: 覆盖到的扇区向下/向上对齐整擦 */
	uint32_t aligned_off = (off / erase_size) * erase_size;
	uint32_t end_off     = off + len;
	uint32_t aligned_end = ((end_off + erase_size - 1U) / erase_size) * erase_size;
	if (aligned_end > area->fa_size)
		return ERR_ARG;

	struct vfs_flash_erase_arg arg = {
		.offset = aligned_off,
		.len	= (size_t)(aligned_end - aligned_off),
	};
	return device_ioctl(pdev, FLASH_CMD_ERASE, &arg, sizeof(arg),
			    FLASH_BRIDGE_IOCTL_TIMEOUT_MS) == MINI_OK
		       ? ERR_OK
		       : ERR_OTA_HW;
}

static int ota_flash_write(const flash_area_t *area, uint32_t off, const void *buf, uint32_t len)
{
	struct device *pdev = ota_area_dev(area, NULL);
	if (!pdev || !buf)
		return ERR_ARG;
	if (len == 0U)
		return ERR_OK;

	struct vfs_flash_rw_arg arg = {
		.offset = off,
		.buf	= (void *)buf,
		.len	= (size_t)len,
	};
	return device_ioctl(pdev, FLASH_CMD_WRITE, &arg, sizeof(arg),
			    FLASH_BRIDGE_IOCTL_TIMEOUT_MS) == MINI_OK
		       ? ERR_OK
		       : ERR_OTA_HW;
}

static int ota_flash_read(const flash_area_t *area, uint32_t off, void *buf, uint32_t len)
{
	struct device *pdev = ota_area_dev(area, NULL);
	if (!pdev || !buf)
		return ERR_ARG;
	if (len == 0U)
		return ERR_OK;

	struct vfs_flash_rw_arg arg = {
		.offset = off,
		.buf	= buf,
		.len	= (size_t)len,
	};
	return device_ioctl(pdev, FLASH_CMD_READ, &arg, sizeof(arg),
			    FLASH_BRIDGE_IOCTL_TIMEOUT_MS) == MINI_OK
		       ? ERR_OK
		       : ERR_OTA_HW;
}

static int ota_flash_get_sectors(const flash_area_t *area, uint32_t max_count,
				 flash_sector_t *sectors, uint32_t *count)
{
	int	       idx  = -1;
	struct device *pdev = ota_area_dev(area, &idx);
	if (!pdev || !sectors || !count)
		return ERR_ARG;

	uint32_t erase_size = g_ota_erase_sizes[idx];
	if (erase_size == 0U)
		return ERR_OTA_HW;

	uint32_t total = area->fa_size / erase_size;
	if (total > max_count)
		return ERR_BUF_TOO_SMALL;

	for (uint32_t i = 0U; i < total; i++) {
		sectors[i].fs_off  = i * erase_size;
		sectors[i].fs_size = erase_size;
	}
	*count = total;
	return ERR_OK;
}

static const flash_ops_t g_ota_flash_ops = {
	.open	     = ota_flash_open,
	.erase	     = ota_flash_erase,
	.write	     = ota_flash_write,
	.read	     = ota_flash_read,
	.get_sectors = ota_flash_get_sectors,
};

mt_err_t mini_ota_flash_bind_devs(const struct mini_ota_flash_map *map)
{
	if (!map)
		return MINI_ERR_INVAL;
	if (!map->image0 && !map->image1 && !map->bootloader && !map->state)
		return MINI_ERR_INVAL;

	g_ota_devs[0] = map->image0;
	g_ota_devs[1] = map->image1;
	g_ota_devs[2] = map->bootloader;
	g_ota_devs[3] = map->state;

	if (flash_ops_register(&g_ota_flash_ops) != ERR_OK)
		return MINI_ERR_INVAL;

	return MINI_OK;
}

#else

mt_err_t mini_ota_flash_bind_devs(const struct mini_ota_flash_map *map)
{
	MINI_UNUSED_PARAM(map);
	return MINI_ERR_NOTSUPP;
}

#endif /* CONFIG_MINI_OTA */
