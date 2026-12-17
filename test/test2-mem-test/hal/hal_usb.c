/**
 * @file hal_usb.c
 * @brief STM32F103C8T6 USB Device 底层硬件钩子 HAL (基于 ST HAL stm32f1xx_hal_pcd.h + LL RCC/GPIO)
 * @note  STM32F103C8T6 移植要点:
 *        - 仅支持 Full-Speed USB Device (high_speed != 0 返回 MINI_ERR_NOTSUPP)
 *        - 72 MHz 主频走 PLL/1.5 = 48 MHz, 48 MHz 主频走 PLL/1 = 48 MHz
 *        - hw_init 仅准备时钟、可选引脚与 HAL_PCD_Init，不提前开 NVIC 中断也不拉起枚举
 *        - 整个文件由 CONFIG_USB 守门: 未开启 CONFIG_USB 时 hal/usb 不在 include 路径中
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

#include "f103_hal_common.h"
#include "hal_usb.h"
#include "status.h"
#include "stm32f1xx_hal.h"
#include "stm32f1xx_ll_rcc.h"
#include <string.h>

static PCD_HandleTypeDef s_usb_pcd;

static void usb_pin_apply(const struct hal_usb_pin_cfg *pin)
{
	GPIO_TypeDef *port;
	uint32_t      ll_pin;

	if ((pin->port == 0U) || (pin->pin == 0U))
		return;

	f103_gpio_enable_clk(pin->port, 0U);
	port   = (GPIO_TypeDef *)pin->port;
	ll_pin = f103_gpio_to_ll_pin(pin->pin);

	LL_GPIO_SetPinMode(port, ll_pin, LL_GPIO_MODE_ALTERNATE);
	LL_GPIO_SetPinSpeed(port, ll_pin, LL_GPIO_SPEED_FREQ_HIGH);
	LL_GPIO_SetPinOutputType(port, ll_pin, LL_GPIO_OUTPUT_PUSHPULL);

	if (pin->af != 0U)
		f103_afio_apply_remap(pin->af);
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
	if ((dev == NULL) || (cfg == NULL))
		return MINI_ERR_INVAL;
	if (cfg->high_speed != 0U)
		return MINI_ERR_NOTSUPP;

	if (dev->hw_inited != 0U)
		(void)hal_usb_hw_deinit(dev);

	dev->cfg       = *cfg;
	dev->hw_inited = 0U;

	/* USB FS 固定需要 48 MHz 时钟 */
	if (SystemCoreClock == 48000000U)
		LL_RCC_SetUSBClockSource(LL_RCC_USB_CLKSOURCE_PLL);
	else
		LL_RCC_SetUSBClockSource(LL_RCC_USB_CLKSOURCE_PLL_DIV_1_5);

	LL_APB1_GRP1_EnableClock(LL_APB1_GRP1_PERIPH_USB);

	usb_pin_apply(&cfg->dp);
	usb_pin_apply(&cfg->dm);

	(void)memset(&s_usb_pcd, 0, sizeof(s_usb_pcd));
	s_usb_pcd.Instance	     = (cfg->usb_base != 0U) ? (PCD_TypeDef *)cfg->usb_base : USB;
	s_usb_pcd.Init.dev_endpoints = 8U;
	s_usb_pcd.Init.speed	     = PCD_SPEED_FULL;
	s_usb_pcd.Init.low_power_enable	       = DISABLE;
	s_usb_pcd.Init.lpm_enable	       = DISABLE;
	s_usb_pcd.Init.battery_charging_enable = DISABLE;

	if (HAL_PCD_Init(&s_usb_pcd) != HAL_OK)
	{
		dev->priv = NULL;
		return MINI_ERR_IO;
	}

	dev->priv      = &s_usb_pcd;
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
	if (dev == NULL)
		return MINI_ERR_INVAL;

	if (dev->hw_inited != 0U)
	{
		if (dev->cfg.irqn >= 0)
			NVIC_DisableIRQ((IRQn_Type)dev->cfg.irqn);
		if (dev->priv != NULL)
			(void)HAL_PCD_DeInit((PCD_HandleTypeDef *)dev->priv);
		LL_APB1_GRP1_DisableClock(LL_APB1_GRP1_PERIPH_USB);
		dev->priv      = NULL;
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
	IRQn_Type irqn;

	if (dev == NULL)
		return MINI_ERR_INVAL;

	irqn = (dev->cfg.irqn >= 0) ? (IRQn_Type)dev->cfg.irqn : USB_LP_CAN1_RX0_IRQn;
	NVIC_SetPriority(irqn, 5U);
	NVIC_EnableIRQ(irqn);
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
	IRQn_Type irqn;

	if (dev == NULL)
		return MINI_ERR_INVAL;

	irqn = (dev->cfg.irqn >= 0) ? (IRQn_Type)dev->cfg.irqn : USB_LP_CAN1_RX0_IRQn;
	NVIC_DisableIRQ(irqn);
	return MINI_OK;
}

#endif /* CONFIG_USB */
