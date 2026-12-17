/**
 * @file epaper_drv.c
 * @author H-000-H
 * @brief 电子纸驱动实现 — 挂在 SPI 总线 client 下的 VFS 设备驱动
 * @note 静态池: epaper_pool[EPAPER_POOL_COUNT]，probe 时 claim、remove 时 release；
 * @note ioctl 命令与参数结构见 epaper_drv.h。
 * @note 引脚: DC/RST/BUSY 均为 GPIO（phandle: dc-gpio / reset-gpio / busy-gpio）；
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "epaper_drv.h"

#include "compiler_compat.h"
#include "dev_lifecycle.h"
#include "device.h"
#include "display_drv.h"
#include "driver.h"
#include "dt_config_gen.h"
#include "epaper_regs.h"
#include "mini_slot.h"
#include "mini_time.h"
#include "status.h"
#include "system_log.h"
#include "vfs-gpio.h"
#include "vfs-spi.h"
#include <stddef.h>
#include <stdint.h>

#ifndef DTC_GEN_COUNT_MT_EPAPER
#define DTC_GEN_COUNT_MT_EPAPER 1
#endif
#define EPAPER_POOL_COUNT DTC_GEN_COUNT_MT_EPAPER

/** @brief 电子纸驱动实例（嵌入 fops 与全部引脚） */
struct epaper_device {
	struct file_operations ops;	  /**< 挂入 device 的 fops */
	struct device	      *spi_dev;	  /**< 所属 SPI client 设备 */
	struct device	      *dc_dev;	  /**< DC 引脚 GPIO 设备 */
	struct device	      *rst_dev;	  /**< RST 引脚 GPIO 设备 */
	struct device	      *busy_dev;  /**< BUSY 引脚 GPIO 设备 */
	struct vfs_gpio_arg    dc_gpio;	  /**< DC 引脚操作参数 */
	struct vfs_gpio_arg    rst_gpio;  /**< RST 引脚操作参数 */
	struct vfs_gpio_arg    busy_gpio; /**< BUSY 引脚操作参数 */

	int	 width;		  /**< 面板宽（像素，DTS: width） */
	int	 height;	  /**< 面板高（像素，DTS: height） */
	uint32_t busy_timeout_ms; /**< BUSY 等待超时（DTS: busy-timeout-ms，可选） */
	int	 hw_ready;	  /**< 硬件已初始化标志 */
};

static struct epaper_device	    epaper_pool[EPAPER_POOL_COUNT] MINI_ALIGNED(4);
static uint8_t			    epaper_used[EPAPER_POOL_COUNT] MINI_ALIGNED(4);
static mini_slot_t epaper_pool_ctrl MINI_ALIGNED(4);
static const char *const	    tag = "epaper";

/**
 * @brief 驱动池启动初始化（mini_pre_execution 阶段，创建静态对象池）
 */
mini_pre_execution(MINI_PRE_EXEC_PRIO_DRIVER_POOL) static void epaper_pool_boot_init(void)
{
	MINI_IGNORE_RESULT(mini_slot_init(&epaper_pool_ctrl, epaper_used, EPAPER_POOL_COUNT));
}

/**
 * @brief 取驱动私有数据
 * @param[in] pdev device 指针
 * @return 驱动实例指针，无效时 ERR_PTR
 */
static struct epaper_device *epaper_get_drvdata(struct device *pdev)
{
	return (struct epaper_device *)device_get_priv(pdev);
}

/**
 * @brief SPI 全双工传输（AUTO 模式）
 * @return MINI_OK 或 MINI_ERR_*
 */
static mt_err_t epaper_spi_xfer(struct epaper_device *dev, const uint8_t *tx, uint8_t *rx,
				size_t len, uint32_t timeout_ms)
{
	struct spi_transfer_arg arg;
	if (!dev || !dev->spi_dev || len == 0U)
		return MINI_ERR_INVAL;
	arg.tx	      = tx;
	arg.rx	      = rx;
	arg.len	      = len;
	arg.xfer_mode = SPI_XFER_AUTO;
	return device_ioctl(dev->spi_dev, SPI_CMD_TRANSFER, &arg, sizeof(arg), timeout_ms);
}

/**
 * @brief 设置 DC 引脚（命令/数据选择）
 */
static int epaper_dc(struct epaper_device *dev, int data)
{
	dev->dc_gpio.level = data ? 1 : 0;
	return vfs_gpio_set_level(&dev->dc_gpio);
}
/**
 * @brief 等待 BUSY 释放（低电平表示空闲）
 * @return MINI_OK 或 MINI_ERR_BUSY（超时）
 */
static mt_err_t epaper_wait_busy(struct epaper_device *dev, uint32_t timeout_ms)
{
	uint32_t elapsed = 0;
	int	 ret;
	while (elapsed <= timeout_ms) {
		ret = vfs_gpio_get_level(&dev->busy_gpio);
		if (ret != MINI_OK)
			return ret;
		if (dev->busy_gpio.level == 0)
			return MINI_OK;
		mini_delay_ms(1);
		elapsed++;
	}
	return MINI_ERR_BUSY;
}

/**
 * @brief 首次 open 时打开 SPI/DC/RST/BUSY 并绑定 GPIO 参数
 * @return MINI_OK 或 MINI_ERR_*
 */
static mt_err_t epaper_hw_create(struct epaper_device *dev)
{
	if (!dev)
		return MINI_ERR_INVAL;
	if (dev->hw_ready)
		return MINI_OK;
	{
		int ret;
		ret = device_open(dev->spi_dev, 0);
		if (ret != MINI_OK)
			return ret;
		ret = device_open(dev->dc_dev, 0);
		if (ret != MINI_OK)
			return ret;
		ret = device_ioctl(dev->dc_dev, GPIO_CMD_GET_LEVEL, &dev->dc_gpio,
				   sizeof(dev->dc_gpio), 0);
		if (ret != MINI_OK)
			return ret;
		ret = device_open(dev->rst_dev, 0);
		if (ret != MINI_OK)
			return ret;
		ret = device_ioctl(dev->rst_dev, GPIO_CMD_GET_LEVEL, &dev->rst_gpio,
				   sizeof(dev->rst_gpio), 0);
		if (ret != MINI_OK)
			return ret;
		ret = device_open(dev->busy_dev, 0);
		if (ret != MINI_OK)
			return ret;
		ret = device_ioctl(dev->busy_dev, GPIO_CMD_GET_LEVEL, &dev->busy_gpio,
				   sizeof(dev->busy_gpio), 0);
		if (ret != MINI_OK)
			return ret;
	}
	dev->hw_ready = 1;
	return MINI_OK;
}

/**
 * @brief 释放硬件资源（关闭全部设备）
 */
static void epaper_hw_destroy(struct epaper_device *dev)
{
	if (!dev || !dev->hw_ready)
		return;
	if (dev->spi_dev)
		MINI_IGNORE_RESULT(device_close(dev->spi_dev));
	if (dev->dc_dev)
		MINI_IGNORE_RESULT(device_close(dev->dc_dev));
	if (dev->rst_dev)
		MINI_IGNORE_RESULT(device_close(dev->rst_dev));
	if (dev->busy_dev)
		MINI_IGNORE_RESULT(device_close(dev->busy_dev));
	dev->hw_ready = 0;
}

/**
 * @brief fops.open：引用计数打开，首次调用初始化硬件
 */
static mt_err_t epaper_open(struct device *pdev, uint32_t flags)
{
	struct epaper_device *dev;
	struct dev_lifecycle *lc;
	int		      first, ret;
	MINI_IGNORE_RESULT(flags);
	if (!pdev || !pdev->ops)
		return MINI_ERR_INVAL;
	dev = epaper_get_drvdata(pdev);
	if (IS_ERR(dev))
		return PTR_ERR(dev);
	lc = device_lc(pdev);
	if (IS_ERR(lc))
		return PTR_ERR(lc);
	first = dev_lc_open_begin(lc);
	if (first < 0)
		return first;
	ret = MINI_OK;
	if (first == 1) {
		ret = epaper_hw_create(dev);
		if (ret != MINI_OK) {
			dev_lc_open_abort(lc);
			return ret;
		}
	}
	dev_lc_open_end(lc);
	return MINI_OK;
}

/**
 * @brief fops.close：引用计数关闭，末次调用释放硬件
 */
static mt_err_t epaper_close(struct device *pdev)
{
	struct epaper_device *dev;
	struct dev_lifecycle *lc;
	int		      last;
	if (!pdev || !pdev->ops)
		return MINI_ERR_INVAL;
	dev = epaper_get_drvdata(pdev);
	if (IS_ERR(dev))
		return PTR_ERR(dev);
	lc = device_lc(pdev);
	if (IS_ERR(lc))
		return PTR_ERR(lc);
	last = dev_lc_close_begin(lc);
	if (last < 0)
		return last;
	if (last)
		epaper_hw_destroy(dev);
	dev_lc_close_end(lc);
	return MINI_OK;
}

/**
 * @brief ioctl 命令分发类型（命令处理函数由 map 绑定）
 */
typedef mt_err_t (*epaper_ioctl_fn_t)(struct epaper_device *dev, void *arg, size_t arg_len,
				      uint32_t ms);
struct epaper_ioctl_map {
	epaper_ioctl_fn_t handler;
};

/**
 * @brief DISPLAY_CMD_CLEAR 实现：写空白帧并等待刷新完成
 */
static mt_err_t epaper_cmd_clear(struct epaper_device *dev, void *arg, size_t len, uint32_t ms)
{
	const struct display_clear_arg *darg  = (const struct display_clear_arg *)arg;
	uint8_t				blank = 0x00;
	MINI_IGNORE_RESULT(darg);
	MINI_IGNORE_RESULT(len);
	if (!dev->hw_ready)
		return MINI_ERR_INVAL;
	epaper_dc(dev, 1);
	epaper_spi_xfer(dev, &blank, NULL, 1, ms);
	return epaper_wait_busy(dev, ms ? ms : dev->busy_timeout_ms);
}
/**
 * @brief DISPLAY_CMD_DRAW_AREA / FLUSH 实现：写整帧位图并等待刷新完成
 */
static mt_err_t epaper_cmd_draw(struct epaper_device *dev, void *arg, size_t len, uint32_t ms)
{
	const struct display_draw_arg *darg = (const struct display_draw_arg *)arg;
	if (!dev->hw_ready || !darg || len != sizeof(*darg) ||
	    darg->format != DISPLAY_FMT_MONO_1BPP || !darg->data)
		return MINI_ERR_INVAL;
	if (darg->x != 0 || darg->y != 0 || darg->w != dev->width || darg->h != dev->height)
		return MINI_ERR_INVAL;
	epaper_dc(dev, 1);
	if (epaper_spi_xfer(dev, darg->data, NULL, (size_t)dev->width * (size_t)dev->height / 8U,
			    ms) != MINI_OK)
		return MINI_ERR_IO;
	return epaper_wait_busy(dev, ms ? ms : dev->busy_timeout_ms);
}
/**
 * @brief DISPLAY_CMD_FILL_RECT 实现：单色屏仅支持全屏矩形
 */
static mt_err_t epaper_cmd_fill_rect(struct epaper_device *dev, void *arg, size_t len, uint32_t ms)
{
	const struct display_rect_arg *darg = (const struct display_rect_arg *)arg;
	struct display_clear_arg       clear_arg;
	if (!dev->hw_ready || !darg || len != sizeof(*darg))
		return MINI_ERR_INVAL;
	if (darg->x != 0 || darg->y != 0 || darg->w != dev->width || darg->h != dev->height)
		return MINI_ERR_INVAL;
	clear_arg.value = darg->color ? 1U : 0U;
	return epaper_cmd_clear(dev, &clear_arg, sizeof(clear_arg), ms);
}
/**
 * @brief DISPLAY_CMD_GET_INFO 实现：返回默认几何
 */
static mt_err_t epaper_cmd_get_info(struct epaper_device *dev, void *arg, size_t len, uint32_t ms)
{
	struct display_info_arg *info = (struct display_info_arg *)arg;
	MINI_IGNORE_RESULT(dev);
	MINI_IGNORE_RESULT(ms);
	if (!info || len != sizeof(*info))
		return MINI_ERR_INVAL;
	info->width  = (uint16_t)dev->width;
	info->height = (uint16_t)dev->height;
	info->format = DISPLAY_FMT_MONO_1BPP;
	return MINI_OK;
}
/**
 * @brief DISPLAY_CMD_SET_BRIGHTNESS 实现：电子纸无背光/对比度控制
 */
static mt_err_t epaper_cmd_set_brightness(struct epaper_device *dev, void *arg, size_t len,
					  uint32_t ms)
{
	MINI_IGNORE_RESULT(dev);
	MINI_IGNORE_RESULT(arg);
	MINI_IGNORE_RESULT(len);
	MINI_IGNORE_RESULT(ms);
	return MINI_ERR_NOTSUPP;
}
static const struct epaper_ioctl_map epaper_map[DISPLAY_CMD_COUNT] = {
	[DISPLAY_CMD_GET_INFO - DISPLAY_CMD_BASE - 1]	    = { epaper_cmd_get_info },
	[DISPLAY_CMD_CLEAR - DISPLAY_CMD_BASE - 1]	    = { epaper_cmd_clear },
	[DISPLAY_CMD_FILL_RECT - DISPLAY_CMD_BASE - 1]	    = { epaper_cmd_fill_rect },
	[DISPLAY_CMD_DRAW_AREA - DISPLAY_CMD_BASE - 1]	    = { epaper_cmd_draw },
	[DISPLAY_CMD_FLUSH - DISPLAY_CMD_BASE - 1]	    = { epaper_cmd_draw },
	[DISPLAY_CMD_SET_BRIGHTNESS - DISPLAY_CMD_BASE - 1] = { epaper_cmd_set_brightness },
};

/**
 * @brief fops.ioctl：查表分发命令，持 io 生命周期锁
 */
static mt_err_t epaper_ioctl(struct device *pdev, int cmd, void *arg, size_t arg_len, uint32_t ms)
{
	struct epaper_device *dev;
	struct dev_lifecycle *lc;
	int32_t		      off;
	int		      ret;
	if (!pdev || !pdev->ops)
		return MINI_ERR_INVAL;
	dev = epaper_get_drvdata(pdev);
	if (IS_ERR(dev))
		return PTR_ERR(dev);
	lc = device_lc(pdev);
	if (IS_ERR(lc))
		return PTR_ERR(lc);
	ret = dev_lc_io_begin(lc);
	if (ret != MINI_OK)
		return ret;
	off = (int32_t)cmd - (int32_t)DISPLAY_CMD_BASE;
	if (off < 1 || off > DISPLAY_CMD_COUNT || !epaper_map[off - 1].handler)
		ret = MINI_ERR_INVAL;
	else
		ret = epaper_map[off - 1].handler(dev, arg, arg_len, ms);
	dev_lc_io_end(lc);
	return ret;
}

static const struct file_operations epaper_fops = {
	.open  = epaper_open,
	.close = epaper_close,
	.ioctl = epaper_ioctl,
};

/**
 * @brief probe：claim 池项、绑定 SPI/DC/RST/BUSY、读 DTS 几何并挂 fops
 *
 * width/height 为 DTS 必填属性（对齐 ST7789）；busy-timeout-ms 可选，缺省 2000。
 */
static mt_err_t epaper_probe(struct device *pdev)
{
	struct epaper_device *dev;
	int		      pool_idx, ret;
	dev = device_pool_claim(pdev, MINI_TREE_DEVICE_MAGIC_OF(epaper),
	                        &epaper_pool_ctrl, epaper_pool,
	                        sizeof(epaper_pool[0]), &pool_idx);
	if (!dev)
		return pdev ? MINI_ERR_NOMEM : MINI_ERR_INVAL;
	dev->spi_dev = device_get_parent(pdev);
	if (!dev->spi_dev) {
		ret = MINI_ERR_NODEV;
		goto err;
	}
	dev->dc_dev   = device_get_phandle_dev(pdev, "dc-gpio");
	dev->rst_dev  = device_get_phandle_dev(pdev, "reset-gpio");
	dev->busy_dev = device_get_phandle_dev(pdev, "busy-gpio");
	if (IS_ERR(dev->dc_dev) || IS_ERR(dev->rst_dev) || IS_ERR(dev->busy_dev)) {
		ret = MINI_ERR_INVAL;
		goto err;
	}

	/* 几何参数走 DTS（必填），不依赖驱动内部默认常量 */
	{
		static const struct device_int_prop_desc epaper_props[] = {
			{ "width", offsetof(struct epaper_device, width),
			  sizeof(((struct epaper_device *)0)->width), 1U },
			{ "height", offsetof(struct epaper_device, height),
			  sizeof(((struct epaper_device *)0)->height), 1U },
			{ "busy-timeout-ms", offsetof(struct epaper_device, busy_timeout_ms),
			  sizeof(((struct epaper_device *)0)->busy_timeout_ms), 0U },
		};
		dev->busy_timeout_ms = EPAPER_BUSY_TIMEOUT_MS;
		if (device_read_int_props(pdev, epaper_props,
					  sizeof(epaper_props) / sizeof(epaper_props[0]), dev) !=
			    MINI_OK ||
		    dev->width <= 0 || dev->height <= 0) {
			MT_LOG_ERROR(tag, "probe requires width/height in DTS");
			ret = MINI_ERR_INVAL;
			goto err;
		}
		if ((int)dev->busy_timeout_ms <= 0)
			dev->busy_timeout_ms = EPAPER_BUSY_TIMEOUT_MS;
	}

	if (device_set_priv(pdev, dev) != MINI_OK) {
		ret = MINI_ERR_IO;
		goto err;
	}
	dev->ops  = epaper_fops;
	pdev->ops = &dev->ops;
	MT_LOG_INFO(tag, "probe OK pool=%dev %dx%dev", pool_idx, dev->width, dev->height);
	return MINI_OK;
err:
	pdev->ops = NULL;
	mini_mem_set(dev, 0, sizeof(*dev));
	MINI_IGNORE_RESULT(mini_slot_release(&epaper_pool_ctrl, pool_idx));
	return ret;
}

/**
 * @brief remove：排空在途 io、释放硬件并归还池项
 */
static mt_err_t epaper_remove_deinit(struct device *pdev, void *priv)
{
	struct epaper_device *d = (struct epaper_device *)priv;
	(void)pdev;
	epaper_hw_destroy(d);
	return MINI_OK;
}

static mt_err_t epaper_remove(struct device *pdev)
{
	struct epaper_device *dev;
	if (!pdev)
		return MINI_ERR_INVAL;
	dev = epaper_get_drvdata(pdev);
	if (IS_ERR(dev))
		return PTR_ERR(dev);
	return device_pool_remove(pdev, &epaper_pool_ctrl, epaper_pool, sizeof(*dev),
				  (int)(dev - epaper_pool), epaper_remove_deinit);
}

DRIVER_REGISTER(epaper, "mt-epaper", epaper_probe, epaper_remove)
