/**
 * @file usb_bus.c
 * @author H-000-H
 * @brief USB 总线 bus 层实现 (委托 bus.c 统一生命周期 + O(1) 句柄快路径)
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "usb_bus.h"

#include "board_define_usb.h"
#include "bus.h"
#include "compiler_compat.h"
#include "device.h"
#include "hal_usb.h"
#include "mini_time.h"
#include "status.h"
#include "system_log.h"
#include "usb_tusb_port.h"

#define USB_BUS_HOST_MAX ((USB_VFS_PRIV_COUNT) > 0 ? (USB_VFS_PRIV_COUNT) : 1)
#define USB_BUS_CLIENT_MAX ((USB_VFS_CLIENT_COUNT) > 0 ? (USB_VFS_CLIENT_COUNT) : 1)

/** @brief USB host 运行时描述符 (首成员嵌入 bus_host_desc) */
struct usb_bus_host {
	struct bus_host_desc	base;	  /**< 公共生命周期基类 */
	struct hal_usb_bus_host hal_host; /**< 嵌入 HAL host */
	int			tusb_inited;
	uint8_t			rhport;
};

/** @brief USB client 运行时描述符 (首成员嵌入 bus_client_desc) */
struct usb_bus_client {
	struct bus_client_desc base; /**< 公共 client 基类 */
	enum usb_client_class  cls;  /**< CDC / ECM / HID */
};

static struct usb_bus_host   usb_hosts[USB_BUS_HOST_MAX];
static uint8_t		     usb_host_used[USB_BUS_HOST_MAX];
static struct bus_pool	     usb_host_pool;

static struct usb_bus_client usb_clients[USB_BUS_CLIENT_MAX];
static uint8_t		     usb_client_used[USB_BUS_CLIENT_MAX];
static struct bus_pool	     usb_client_pool;

static struct usb_bus_host *irq_host;
static const char *const    tag = "usb_bus";

mini_pre_execution(MINI_PRE_EXEC_PRIO_RES_POOL) static void usb_bus_pool_init(void)
{
	bus_pool_init(&usb_host_pool, usb_hosts, usb_host_used, sizeof(usb_hosts[0]),
		      USB_BUS_HOST_MAX);
	bus_pool_init(&usb_client_pool, usb_clients, usb_client_used, sizeof(usb_clients[0]),
		      USB_BUS_CLIENT_MAX);
}

MINI_STATIC_INLINE struct usb_bus_host *usb_client_host(const struct usb_bus_client *client)
{
	return (client && client->base.host) ? (struct usb_bus_host *)client->base.host : NULL;
}

static mt_err_t usb_hal_init_cb(void *host_obj, int hw_idx, const void *cfg)
{
	struct usb_bus_host		*host	  = (struct usb_bus_host *)host_obj;
	const struct hal_usb_bus_config *host_cfg = (const struct hal_usb_bus_config *)cfg;
	mt_err_t			 ret;

	MINI_IGNORE_RESULT(hw_idx);
	host->rhport = (uint8_t)host_cfg->rhport;

	ret = hal_usb_bus_host_init(&host->hal_host, host_cfg);
	if (ret != MINI_OK)
		return ret;

	if (usb_tusb_init(host->rhport) != MINI_OK) {
		MINI_IGNORE_RESULT(hal_usb_bus_host_deinit(&host->hal_host));
		return MINI_ERR_IO;
	}

	host->tusb_inited = 1;
	irq_host	  = host;
	MINI_IGNORE_RESULT(hal_usb_irq_enable(&host->hal_host));
	return MINI_OK;
}

static mt_err_t usb_hal_deinit_cb(void *host_obj)
{
	struct usb_bus_host *host = (struct usb_bus_host *)host_obj;

	MINI_IGNORE_RESULT(hal_usb_irq_disable(&host->hal_host));
	if (irq_host == host)
		irq_host = NULL;
	host->tusb_inited = 0;
	return hal_usb_bus_host_deinit(&host->hal_host);
}

mt_err_t usb_bus_host_init(struct device *pdev, const struct hal_usb_bus_config *cfg)
{
	mt_err_t ret =
		bus_host_register(&usb_host_pool, pdev, BUS_TYPE_USB, usb_hal_init_cb, cfg, NULL);
	if (ret == MINI_OK && cfg)
		MT_LOG_INFO(tag, "host init OK rhport=%u", (unsigned)cfg->rhport);
	return ret;
}

mt_err_t usb_bus_host_deinit(struct device *pdev)
{
	return bus_host_unregister(&usb_host_pool, pdev, BUS_TYPE_USB, usb_hal_deinit_cb);
}

mt_err_t usb_bus_client_register(struct device *pdev, enum usb_client_class cls,
				 struct usb_bus_client **out)
{
	struct usb_bus_client *client = NULL;
	mt_err_t	       ret;

	if (!pdev || !out)
		return MINI_ERR_INVAL;

	ret = bus_client_register(&usb_client_pool, pdev, BUS_TYPE_USB,
				  (struct bus_client_desc **)&client);
	if (ret != MINI_OK)
		return ret;

	client->cls = cls;
	*out	    = client;
	return MINI_OK;
}

void usb_bus_client_unregister(struct usb_bus_client *client)
{
	bus_client_unregister(&usb_client_pool, client ? &client->base : NULL, NULL);
}

mt_err_t usb_bus_open(struct usb_bus_client *client)
{
	return bus_client_open_hw(client ? &client->base : NULL, NULL);
}

mt_err_t usb_bus_close(struct usb_bus_client *client)
{
	return bus_client_close_hw(client ? &client->base : NULL, NULL);
}

mt_err_t usb_bus_resolve_xfer_mode(struct usb_bus_client *client, uint32_t xfer_mode)
{
	struct usb_bus_host *host = usb_client_host(client);

	if (!host)
		return MINI_ERR_NODEV;
	return hal_usb_resolve_xfer_mode(&host->hal_host, xfer_mode);
}

void usb_bus_task(void)
{
	if (irq_host && irq_host->tusb_inited)
		usb_tusb_task();
}

int usb_bus_cdc_write(struct usb_bus_client *client, const void *buf, size_t len,
		      uint32_t timeout_ms, uint32_t xfer_mode)
{
	uint32_t start;
	size_t	 done = 0U;
	int	 mode;

	if (!client || client->cls != USB_CLIENT_CDC || !buf)
		return MINI_ERR_INVAL;
	if (!client->base.hw_open)
		return MINI_ERR_NODEV;

	mode = usb_bus_resolve_xfer_mode(client, xfer_mode);
	if (mode < 0)
		return mode;

	if (!usb_tusb_cdc_connected())
		return MINI_ERR_IO;

	start = mini_time_ms();
	while (done < len) {
		uint32_t result =
			usb_tusb_cdc_write((const uint8_t *)buf + done, (uint32_t)(len - done));
		usb_tusb_cdc_write_flush();
		done += result;
		if (done >= len || timeout_ms == 0U || result == 0U)
			break;
		usb_tusb_task();
		if ((mini_time_ms() - start) >= timeout_ms)
			break;
	}
	return (int)done;
}

int usb_bus_cdc_read(struct usb_bus_client *client, void *buf, size_t len, uint32_t timeout_ms,
		     uint32_t xfer_mode)
{
	uint32_t start;
	size_t	 done = 0U;
	int	 mode;

	if (!client || client->cls != USB_CLIENT_CDC || !buf)
		return MINI_ERR_INVAL;
	if (!client->base.hw_open)
		return MINI_ERR_NODEV;

	mode = usb_bus_resolve_xfer_mode(client, xfer_mode);
	if (mode < 0)
		return mode;

	start = mini_time_ms();
	while (done < len) {
		if (usb_tusb_cdc_available()) {
			uint32_t result =
				usb_tusb_cdc_read((uint8_t *)buf + done, (uint32_t)(len - done));
			done += result;
			if (done >= len)
				break;
		} else {
			usb_tusb_task();
			if (timeout_ms == 0U || (mini_time_ms() - start) >= timeout_ms)
				break;
		}
	}
	return (int)done;
}

int usb_bus_ecm_write(struct usb_bus_client *client, const void *frame, size_t len,
		      uint32_t timeout_ms, uint32_t xfer_mode)
{
	int mode;

	MINI_IGNORE_RESULT(timeout_ms);
	if (!client || client->cls != USB_CLIENT_ECM || !frame || len == 0U)
		return MINI_ERR_INVAL;
	if (!client->base.hw_open)
		return MINI_ERR_NODEV;

	mode = usb_bus_resolve_xfer_mode(client, xfer_mode);
	if (mode < 0)
		return mode;

	return usb_net_frame_push_tx(frame, len);
}

int usb_bus_ecm_read(struct usb_bus_client *client, void *frame, size_t len, uint32_t timeout_ms,
		     uint32_t xfer_mode)
{
	uint32_t start;
	int	 result, mode;

	if (!client || client->cls != USB_CLIENT_ECM || !frame || len == 0U)
		return MINI_ERR_INVAL;
	if (!client->base.hw_open)
		return MINI_ERR_NODEV;

	mode = usb_bus_resolve_xfer_mode(client, xfer_mode);
	if (mode < 0)
		return mode;

	start = mini_time_ms();
	for (;;) {
		result = usb_net_frame_pop_rx(frame, len);
		if (result != 0)
			return result;
		usb_tusb_task();
		if (timeout_ms == 0U || (mini_time_ms() - start) >= timeout_ms)
			return MINI_ERR_TIMEOUT;
	}
}

int usb_bus_hid_write(struct usb_bus_client *client, const void *report, size_t len,
		      uint32_t timeout_ms, uint32_t xfer_mode)
{
	int mode;

	MINI_IGNORE_RESULT(timeout_ms);
	if (!client || client->cls != USB_CLIENT_HID || !report || len == 0U)
		return MINI_ERR_INVAL;
	if (!client->base.hw_open)
		return MINI_ERR_NODEV;

	mode = usb_bus_resolve_xfer_mode(client, xfer_mode);
	if (mode < 0)
		return mode;

	if (!usb_tusb_hid_ready())
		return MINI_ERR_IO;
	if (usb_tusb_hid_report(0, report, (uint16_t)len) != MINI_OK)
		return MINI_ERR_IO;
	return (int)len;
}