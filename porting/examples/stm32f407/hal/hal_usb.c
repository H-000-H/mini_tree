/**
 * @file hal_usb.c
 * @brief STM32F407ZGT6 USB OTG FS/HS 板级底层硬件钩子强实现 (100% LL GPIO/RCC + CMSIS OTG)
 *
 * 对齐新版 mini_tree/hal/usb/hal_usb.h 契约:
 *   - 关闭 CONFIG_USB 时编译为空单元 (mini_tree.cmake 不暴露 hal/usb 头路径)。
 *   - 开启 CONFIG_USB + CONFIG_USB_TINYUSB=y 时，协议栈与 CDC/NET/HID 数据面由
 *     mini_tree 内置 hal_usb_tusb.c / hal_usb_tusb_desc.c 提供，本文件只实现 4 个硬件钩子
 *     (hal_usb_hw_init / hal_usb_hw_deinit / hal_usb_irq_enable / hal_usb_irq_disable)。
 *   - 相比旧版 hal_usb_stm32.c: 去除 ST HAL_GPIO_Init 改用纯 LL_GPIO_Init，补齐 VBUS Sensing
 *     (USB_OTG_GCCFG_NOVBUSSENS / VBUSBSEN) 配置，并兼容新 API 签名。
 *
 * +--------------------------------------------------------------------------------------------------+
 * | VFS (vfs-usb.c) DTS -> HAL 字段映射                                                              |
 * +------+---------------------------------------------+---------------------------------------------+
 * | 级别 | DTS 属性                                    | HAL 配置字段                                |
 * +------+---------------------------------------------+---------------------------------------------+
 * | 必选 | usb-base / rhport (或 reg)                  | cfg.usb_base / cfg.rhport                   |
 * | 可选 | irqn / high-speed / vbus-sense / dma-enable | cfg.{irqn,high_speed,vbus_sense,dma_enable} |
 * | 可选 | dp-{port,pin,af} / dm-{port,pin,af}         | cfg.dp.* / cfg.dm.*                         |
 * +------+---------------------------------------------+---------------------------------------------+
 */
#include "config.h"

#if defined(CONFIG_USB)

#include "f407_hal_common.h"
#include "hal_usb.h"
#include "stm32f4xx.h"
#include "stm32f4xx_ll_bus.h"
#include "stm32f4xx_ll_gpio.h"

static mt_err_t usb_config_af_pin(const struct hal_usb_pin_cfg *pin)
{
	if (!pin || pin->port == 0U)
	{
		return MINI_OK; /* 专用 PHY 引脚 port=0 时跳过 */
	}
	if (pin->pin == 0U)
	{
		return MINI_ERR_INVAL;
	}

	f407_gpio_clk_enable(pin->port, 0U);

	LL_GPIO_InitTypeDef init;
	LL_GPIO_StructInit(&init);
	init.Pin	= pin->pin;
	init.Mode	= LL_GPIO_MODE_ALTERNATE;
	init.Pull	= LL_GPIO_PULL_NO;
	init.Speed	= LL_GPIO_SPEED_FREQ_VERY_HIGH;
	init.OutputType = LL_GPIO_OUTPUT_PUSHPULL;
	init.Alternate	= pin->af;
	return (LL_GPIO_Init((GPIO_TypeDef *)pin->port, &init) == SUCCESS) ? MINI_OK
									   : MINI_ERR_INVAL;
}

static void usb_reset_pin(const struct hal_usb_pin_cfg *pin)
{
	if (!pin || pin->port == 0U || pin->pin == 0U)
	{
		return;
	}
	GPIO_TypeDef *port = (GPIO_TypeDef *)pin->port;
	LL_GPIO_SetPinMode(port, pin->pin, LL_GPIO_MODE_ANALOG);
	LL_GPIO_SetPinPull(port, pin->pin, LL_GPIO_PULL_NO);
}

static mt_err_t usb_periph_clk_enable(uintptr_t usb_base)
{
	if (usb_base == USB_OTG_FS_PERIPH_BASE)
	{
		LL_AHB2_GRP1_EnableClock(LL_AHB2_GRP1_PERIPH_OTGFS);
		return MINI_OK;
	}
#ifdef USB_OTG_HS_PERIPH_BASE
	if (usb_base == USB_OTG_HS_PERIPH_BASE)
	{
		LL_AHB1_GRP1_EnableClock(LL_AHB1_GRP1_PERIPH_OTGHS);
		return MINI_OK;
	}
#endif
	return MINI_ERR_INVAL;
}

static void usb_periph_clk_disable(uintptr_t usb_base)
{
	if (usb_base == USB_OTG_FS_PERIPH_BASE)
	{
		LL_AHB2_GRP1_DisableClock(LL_AHB2_GRP1_PERIPH_OTGFS);
	}
#ifdef USB_OTG_HS_PERIPH_BASE
	else if (usb_base == USB_OTG_HS_PERIPH_BASE)
	{
		LL_AHB1_GRP1_DisableClock(LL_AHB1_GRP1_PERIPH_OTGHS);
	}
#endif
}

/**
 * @brief 初始化 USB 控制器底层时钟、PHY 与可选引脚
 * @note  平台内部约定:
 *        - 应做: dev==NULL 或 cfg==NULL 返回 MINI_ERR_INVAL; 缓存 cfg 到 dev->cfg, 开启 USB 时钟/电源域/PHY;
 *          仅当 cfg->dp.port != 0 / cfg->dm.port != 0 时配置对应 GPIO AF (专用 USB PHY 引脚无需操作 GPIO);
 *          成功后置 dev->hw_inited = 1。
 *        - 不应做: 不得在此使能 USB NVIC/PLIC 中断 (由协议栈就绪后的 hal_usb_irq_enable 负责),
 *          也不得在此提前拉高 D+ 上拉或启动协议栈枚举。
 */
mt_err_t hal_usb_hw_init(struct hal_usb_dev *dev, const struct hal_usb_config *cfg)
{
	if (!dev || !cfg || cfg->usb_base == 0U)
	{
		return MINI_ERR_INVAL;
	}
	if (dev->hw_inited != 0U)
	{
		MINI_IGNORE_RESULT(hal_usb_hw_deinit(dev));
	}

	MINI_IGNORE_RESULT(mini_mem_set(dev, 0, sizeof(*dev)));
	dev->cfg = *cfg;

	mt_err_t ret = usb_config_af_pin(&cfg->dp);
	if (ret != MINI_OK)
	{
		return ret;
	}
	ret = usb_config_af_pin(&cfg->dm);
	if (ret != MINI_OK)
	{
		usb_reset_pin(&cfg->dp);
		return ret;
	}

	ret = usb_periph_clk_enable(cfg->usb_base);
	if (ret != MINI_OK)
	{
		usb_reset_pin(&cfg->dp);
		usb_reset_pin(&cfg->dm);
		return ret;
	}

	/* 按 vbus_sense 配置 OTG 核心 GCCFG 寄存器 (不提前使能 NVIC 或拉高上拉) */
	USB_OTG_GlobalTypeDef *otg = (USB_OTG_GlobalTypeDef *)cfg->usb_base;
	if (cfg->vbus_sense == 0U)
	{
		otg->GCCFG |= USB_OTG_GCCFG_NOVBUSSENS;
		otg->GCCFG &= ~USB_OTG_GCCFG_VBUSBSEN;
		otg->GCCFG &= ~USB_OTG_GCCFG_VBUSASEN;
	}
	else
	{
		otg->GCCFG &= ~USB_OTG_GCCFG_NOVBUSSENS;
		otg->GCCFG |= USB_OTG_GCCFG_VBUSBSEN;
	}

	if (cfg->irqn >= 0)
	{
		NVIC_SetPriority((IRQn_Type)cfg->irqn, 6U);
	}

	dev->hw_inited = 1U;
	return MINI_OK;
}

/**
 * @brief 反初始化 USB 控制器底层硬件
 * @note  平台内部约定:
 *        - 应做: dev==NULL 返回 MINI_ERR_INVAL; 关闭 USB PHY/外设时钟并恢复已配置的 GPIO, 清零 dev->hw_inited。
 *        - 不应做: 不得在未调用 hal_usb_irq_disable 屏蔽中断前直接断电关钟。
 */
mt_err_t hal_usb_hw_deinit(struct hal_usb_dev *dev)
{
	if (!dev)
	{
		return MINI_ERR_INVAL;
	}

	if (dev->hw_inited != 0U)
	{
		MINI_IGNORE_RESULT(hal_usb_irq_disable(dev));
		usb_periph_clk_disable(dev->cfg.usb_base);
		usb_reset_pin(&dev->cfg.dp);
		usb_reset_pin(&dev->cfg.dm);
		dev->hw_inited = 0U;
	}
	return MINI_OK;
}

/**
 * @brief 使能 USB 控制器中断线
 * @note  平台内部约定:
 *        - 应做: dev==NULL 返回 MINI_ERR_INVAL; 按 dev->cfg.irqn 配置合适优先级 (RTOS 下须低于内核可管理阈值)
 *          并使能 NVIC/PLIC 中断。
 *        - 不应做: 不得在硬件与协议栈未完成初始化前调用。
 */
mt_err_t hal_usb_irq_enable(const struct hal_usb_dev *dev)
{
	if (!dev)
	{
		return MINI_ERR_INVAL;
	}
	if (dev->hw_inited != 0U && dev->cfg.irqn >= 0)
	{
		NVIC_EnableIRQ((IRQn_Type)dev->cfg.irqn);
	}
	return MINI_OK;
}

/**
 * @brief 屏蔽 USB 控制器中断线
 * @note  平台内部约定:
 *        - 应做: dev==NULL 返回 MINI_ERR_INVAL; 在 NVIC/PLIC 中屏蔽 dev->cfg.irqn。
 *        - 不应做: 不得清空 dev->cfg 配置快照。
 */
mt_err_t hal_usb_irq_disable(const struct hal_usb_dev *dev)
{
	if (!dev)
	{
		return MINI_ERR_INVAL;
	}
	if (dev->cfg.irqn >= 0)
	{
		NVIC_DisableIRQ((IRQn_Type)dev->cfg.irqn);
	}
	return MINI_OK;
}

#endif /* CONFIG_USB */
