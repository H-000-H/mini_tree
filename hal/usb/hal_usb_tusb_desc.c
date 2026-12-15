/**
 * @file hal_usb_tusb_desc.c
 * @author H-000-H
 * @brief TinyUSB 默认复合设备描述符模板 (全部 MINI_WEAK, 板级/产品定义同名强符号即可覆盖)
 * @note  按 CFG_TUD_CDC (1..2) / CFG_TUD_ECM_RNDIS / CFG_TUD_NCM / CFG_TUD_HID (1..2) 自动组装复合描述符,
 *        使新板移植无需手写数百行 USB 描述符胶水即可直接链接并枚举。
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "compiler_compat.h"
#include "config.h"
#include "tusb.h"
#include <string.h>

#if defined(CONFIG_USB) && defined(CONFIG_USB_TINYUSB)

#ifndef CONFIG_USB_VID
#define CONFIG_USB_VID 0xCAFEU
#endif

#ifndef CONFIG_USB_PID
#define CONFIG_USB_PID                                                                    \
	(uint16_t)(0x4000U | ((CFG_TUD_CDC ? 1U : 0U) << 0) | ((CFG_TUD_HID ? 1U : 0U) << 2) | \
		   (((CFG_TUD_ECM_RNDIS || CFG_TUD_NCM) ? 1U : 0U) << 5))
#endif

enum {
	STRID_LANGID = 0,
	STRID_MANUFACTURER,
	STRID_PRODUCT,
	STRID_SERIAL,
	STRID_CDC,
	STRID_NET,
	STRID_MAC,
	STRID_HID,
};

static const tusb_desc_device_t default_desc_device = {
	.bLength	    = sizeof(tusb_desc_device_t),
	.bDescriptorType    = TUSB_DESC_DEVICE,
	.bcdUSB		    = 0x0200,
	.bDeviceClass	    = TUSB_CLASS_MISC,
	.bDeviceSubClass    = MISC_SUBCLASS_COMMON,
	.bDeviceProtocol    = MISC_PROTOCOL_IAD,
	.bMaxPacketSize0    = CFG_TUD_ENDPOINT0_SIZE,
	.idVendor	    = (uint16_t)CONFIG_USB_VID,
	.idProduct	    = (uint16_t)CONFIG_USB_PID,
	.bcdDevice	    = 0x0100,
	.iManufacturer	    = STRID_MANUFACTURER,
	.iProduct	    = STRID_PRODUCT,
	.iSerialNumber	    = STRID_SERIAL,
	.bNumConfigurations = (CFG_TUD_ECM_RNDIS ? 0x02 : 0x01),
};

MINI_WEAK const uint8_t *tud_descriptor_device_cb(void)
{
	return (const uint8_t *)&default_desc_device;
}

#if CFG_TUD_HID
static const uint8_t default_hid_report_desc[] = {
	TUD_HID_REPORT_DESC_GENERIC_INOUT(CFG_TUD_HID_EP_BUFSIZE)
};

MINI_WEAK const uint8_t *tud_hid_descriptor_report_cb(uint8_t instance)
{
	MINI_UNUSED_PARAM(instance);
	return default_hid_report_desc;
}
#endif

/* 接口编号静态累加 */
enum {
#if CFG_TUD_CDC >= 1
	ITF_NUM_CDC_0,
	ITF_NUM_CDC_0_DATA,
#endif
#if CFG_TUD_CDC >= 2
	ITF_NUM_CDC_1,
	ITF_NUM_CDC_1_DATA,
#endif
#if CFG_TUD_ECM_RNDIS || CFG_TUD_NCM
	ITF_NUM_NET,
	ITF_NUM_NET_DATA,
#endif
#if CFG_TUD_HID >= 1
	ITF_NUM_HID_0,
#endif
#if CFG_TUD_HID >= 2
	ITF_NUM_HID_1,
#endif
	ITF_NUM_TOTAL
};

#define DEFAULT_BULK_EP_SIZE (TUD_OPT_HIGH_SPEED ? 512 : 64)

#define DEFAULT_CFG_TOTAL_LEN                                                \
	(TUD_CONFIG_DESC_LEN +                                               \
	 ((CFG_TUD_CDC >= 1) ? TUD_CDC_DESC_LEN : 0) +                       \
	 ((CFG_TUD_CDC >= 2) ? TUD_CDC_DESC_LEN : 0) +                       \
	 (CFG_TUD_ECM_RNDIS ? TUD_RNDIS_DESC_LEN : 0) +                      \
	 (CFG_TUD_NCM ? TUD_CDC_NCM_DESC_LEN : 0) +                          \
	 ((CFG_TUD_HID >= 1) ? TUD_HID_INOUT_DESC_LEN : 0) +                 \
	 ((CFG_TUD_HID >= 2) ? TUD_HID_INOUT_DESC_LEN : 0))

static const uint8_t default_desc_configuration[] = {
	TUD_CONFIG_DESCRIPTOR(1, ITF_NUM_TOTAL, 0, DEFAULT_CFG_TOTAL_LEN, 0x00, 100),
#if CFG_TUD_CDC >= 1
	TUD_CDC_DESCRIPTOR(ITF_NUM_CDC_0, STRID_CDC, 0x81, 8, 0x02, 0x82, DEFAULT_BULK_EP_SIZE),
#endif
#if CFG_TUD_CDC >= 2
	TUD_CDC_DESCRIPTOR(ITF_NUM_CDC_1, STRID_CDC, 0x83, 8, 0x04, 0x84, DEFAULT_BULK_EP_SIZE),
#endif
#if CFG_TUD_ECM_RNDIS
	TUD_RNDIS_DESCRIPTOR(ITF_NUM_NET, STRID_NET, 0x85, 8, 0x06, 0x86, DEFAULT_BULK_EP_SIZE),
#elif CFG_TUD_NCM
	TUD_CDC_NCM_DESCRIPTOR(ITF_NUM_NET, STRID_NET, STRID_MAC, 0x85, 64, 0x06, 0x86,
			       DEFAULT_BULK_EP_SIZE, CFG_TUD_NET_MTU, 1, 0),
#endif
#if CFG_TUD_HID >= 1
	TUD_HID_INOUT_DESCRIPTOR(ITF_NUM_HID_0, STRID_HID, HID_ITF_PROTOCOL_NONE,
				 sizeof(default_hid_report_desc), 0x07, 0x87,
				 CFG_TUD_HID_EP_BUFSIZE, 5),
#endif
#if CFG_TUD_HID >= 2
	TUD_HID_INOUT_DESCRIPTOR(ITF_NUM_HID_1, STRID_HID, HID_ITF_PROTOCOL_NONE,
				 sizeof(default_hid_report_desc), 0x08, 0x88,
				 CFG_TUD_HID_EP_BUFSIZE, 5),
#endif
};

#if CFG_TUD_ECM_RNDIS
/* 第二套配置描述符: Linux/macOS 自动切换 CDC-ECM (index 1) */
#define ECM_CFG_TOTAL_LEN (DEFAULT_CFG_TOTAL_LEN - TUD_RNDIS_DESC_LEN + TUD_CDC_ECM_DESC_LEN)
static const uint8_t default_desc_ecm_configuration[] = {
	TUD_CONFIG_DESCRIPTOR(2, ITF_NUM_TOTAL, 0, ECM_CFG_TOTAL_LEN, 0x00, 100),
#if CFG_TUD_CDC >= 1
	TUD_CDC_DESCRIPTOR(ITF_NUM_CDC_0, STRID_CDC, 0x81, 8, 0x02, 0x82, DEFAULT_BULK_EP_SIZE),
#endif
#if CFG_TUD_CDC >= 2
	TUD_CDC_DESCRIPTOR(ITF_NUM_CDC_1, STRID_CDC, 0x83, 8, 0x04, 0x84, DEFAULT_BULK_EP_SIZE),
#endif
	TUD_CDC_ECM_DESCRIPTOR(ITF_NUM_NET, STRID_NET, STRID_MAC, 0x85, 64, 0x06, 0x86,
			       DEFAULT_BULK_EP_SIZE, CFG_TUD_NET_MTU),
#if CFG_TUD_HID >= 1
	TUD_HID_INOUT_DESCRIPTOR(ITF_NUM_HID_0, STRID_HID, HID_ITF_PROTOCOL_NONE,
				 sizeof(default_hid_report_desc), 0x07, 0x87,
				 CFG_TUD_HID_EP_BUFSIZE, 5),
#endif
#if CFG_TUD_HID >= 2
	TUD_HID_INOUT_DESCRIPTOR(ITF_NUM_HID_1, STRID_HID, HID_ITF_PROTOCOL_NONE,
				 sizeof(default_hid_report_desc), 0x08, 0x88,
				 CFG_TUD_HID_EP_BUFSIZE, 5),
#endif
};
#endif

MINI_WEAK const uint8_t *tud_descriptor_configuration_cb(uint8_t index)
{
#if CFG_TUD_ECM_RNDIS
	if (index == 1U)
		return default_desc_ecm_configuration;
#else
	MINI_UNUSED_PARAM(index);
#endif
	return default_desc_configuration;
}

static const char *const default_string_desc[] = {
	[STRID_LANGID]	     = (const char[]){ 0x09, 0x04 },
	[STRID_MANUFACTURER] = "mini-tree",
	[STRID_PRODUCT]	     = "mini-tree USB Device",
	[STRID_SERIAL]	     = "MT0001",
	[STRID_CDC]	     = "mini-tree CDC",
	[STRID_NET]	     = "mini-tree USB NIC",
	[STRID_MAC]	     = NULL,
	[STRID_HID]	     = "mini-tree HID",
};

MINI_WEAK const uint16_t *tud_descriptor_string_cb(uint8_t index, uint16_t langid)
{
	static uint16_t desc_str[32];
	uint8_t		chr_count = 0U;

	MINI_UNUSED_PARAM(langid);

	if (index == STRID_LANGID) {
		desc_str[1] = 0x0409U;
		chr_count   = 1U;
	} else if (index == STRID_MAC) {
#if CFG_TUD_ECM_RNDIS || CFG_TUD_NCM
		static const char hex[] = "0123456789ABCDEF";
		for (uint8_t i = 0U; i < 6U; i++) {
			desc_str[1U + chr_count++] =
				(uint16_t)hex[(tud_network_mac_address[i] >> 4) & 0x0FU];
			desc_str[1U + chr_count++] =
				(uint16_t)hex[tud_network_mac_address[i] & 0x0FU];
		}
#else
		return NULL;
#endif
	} else {
		if (index >= (sizeof(default_string_desc) / sizeof(default_string_desc[0])) ||
		    !default_string_desc[index])
			return NULL;
		const char *str = default_string_desc[index];
		while (str[chr_count] != '\0' && chr_count < 31U) {
			desc_str[1U + chr_count] = (uint16_t)(uint8_t)str[chr_count];
			chr_count++;
		}
	}

	desc_str[0] = (uint16_t)((TUSB_DESC_STRING << 8) | (2U * chr_count + 2U));
	return desc_str;
}

#endif /* CONFIG_USB && CONFIG_USB_TINYUSB */
