/**
 * @file hal_usb_esp.c
 * @brief ESP 全系列 USB Device 底层硬件钩子 (基于 <soc/soc_caps.h> + esp_private/usb_phy.h)
 * @note  SOC_USB_OTG_SUPPORTED=1 的芯片 (S2/S3/P4/H4/S31) 走 usb_new_phy()/usb_del_phy();
 *        无 USB OTG 控制器的芯片返回 MINI_ERR_NOTSUPP。
 */

#include "config.h"

#if defined(CONFIG_USB)

#include "hal_usb.h"

#include "compiler_compat.h"
#include "soc/soc_caps.h"
#include "status.h"

#if SOC_USB_OTG_SUPPORTED
#include "esp_private/usb_phy.h"

static usb_phy_handle_t s_usb_phy = NULL;

mt_err_t hal_usb_hw_init(struct hal_usb_dev *dev, const struct hal_usb_config *cfg)
{
	usb_phy_config_t phy_cfg;

	if ((dev == NULL) || (cfg == NULL))
		return MINI_ERR_INVAL;

	MINI_IGNORE_RESULT(mini_mem_set(dev, 0, sizeof(*dev)));
	dev->cfg = *cfg;

	if (s_usb_phy == NULL)
	{
		MINI_IGNORE_RESULT(mini_mem_set(&phy_cfg, 0, sizeof(phy_cfg)));
		phy_cfg.controller = USB_PHY_CTRL_OTG;
		phy_cfg.target	   = (cfg->high_speed != 0U) ? USB_PHY_TARGET_UTMI
							     : USB_PHY_TARGET_INT;
		phy_cfg.otg_mode   = USB_OTG_MODE_DEVICE;
		phy_cfg.otg_speed  = (cfg->high_speed != 0U) ? USB_PHY_SPEED_HIGH
							     : USB_PHY_SPEED_FULL;

		if (usb_new_phy(&phy_cfg, &s_usb_phy) != ESP_OK)
		{
			s_usb_phy = NULL;
			return MINI_ERR_IO;
		}
	}

	dev->hw_inited = true;
	return MINI_OK;
}

mt_err_t hal_usb_hw_deinit(struct hal_usb_dev *dev)
{
	if (dev == NULL)
		return MINI_ERR_INVAL;

	if (s_usb_phy != NULL)
	{
		MINI_IGNORE_RESULT(usb_del_phy(s_usb_phy));
		s_usb_phy = NULL;
	}

	dev->hw_inited = false;
	return MINI_OK;
}

mt_err_t hal_usb_irq_enable(const struct hal_usb_dev *dev)
{
	return (dev != NULL) ? MINI_OK : MINI_ERR_INVAL;
}

mt_err_t hal_usb_irq_disable(const struct hal_usb_dev *dev)
{
	return (dev != NULL) ? MINI_OK : MINI_ERR_INVAL;
}

#else /* !SOC_USB_OTG_SUPPORTED */

mt_err_t hal_usb_hw_init(struct hal_usb_dev *dev, const struct hal_usb_config *cfg)
{
	MINI_UNUSED_PARAM(dev);
	MINI_UNUSED_PARAM(cfg);
	return MINI_ERR_NOTSUPP;
}
mt_err_t hal_usb_hw_deinit(struct hal_usb_dev *dev) { MINI_UNUSED_PARAM(dev); return MINI_ERR_NOTSUPP; }
mt_err_t hal_usb_irq_enable(const struct hal_usb_dev *dev) { MINI_UNUSED_PARAM(dev); return MINI_ERR_NOTSUPP; }
mt_err_t hal_usb_irq_disable(const struct hal_usb_dev *dev) { MINI_UNUSED_PARAM(dev); return MINI_ERR_NOTSUPP; }

#endif /* SOC_USB_OTG_SUPPORTED */
#endif /* CONFIG_USB */
