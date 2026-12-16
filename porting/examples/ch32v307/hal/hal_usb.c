/**
 * @file hal_usb.c
 * @brief CH32V307 USB Device 底层硬件钩子 HAL (基于 WCH SPL ch32v30x_rcc / gpio / core_riscv)
 * @note  CH32V307 移植要点:
 *        - 按 CONFIG_USB 条件编译; 实现 4 个板级硬件钩子 (协议栈与数据面由 mini-tree 提供)
 *        - high_speed=1 走 USBHS (需 CH32V30x_D8C), 否则走 USBFS 按 SystemCoreClock 选分频
 *        - CH32 专用 USB PHY 引脚 port=0 自动跳过 GPIO 配置; hw_init 不提前开 NVIC 中断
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

#include "hal_usb.h"

#include "ch32v30x_gpio.h"
#include "ch32v30x_rcc.h"
#include "core_riscv.h"
#include "status.h"

/* 配置可选 USB D+/D- 引脚 (专用 PHY 引脚 port==0 跳过) */
static void usb_pin_apply(const struct hal_usb_pin_cfg *pin)
{
	GPIO_InitTypeDef init;

	if ((pin->port == 0U) || (pin->pin == 0U))
		return;

	GPIO_StructInit(&init);
	init.GPIO_Pin	= (uint16_t)pin->pin;
	init.GPIO_Mode	= GPIO_Mode_AF_PP;
	init.GPIO_Speed = GPIO_Speed_50MHz;
	GPIO_Init((GPIO_TypeDef *)pin->port, &init);

	if (pin->af != 0U)
	{
		RCC_APB2PeriphClockCmd(RCC_APB2Periph_AFIO, ENABLE);
		GPIO_PinRemapConfig(pin->af, ENABLE);
	}
}

/* 1. 板级硬件控制器钩子 (所有平台覆盖)                                        */
/* -------------------------------------------------------------------------- */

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

	if (dev->hw_inited != 0U)
		(void)hal_usb_hw_deinit(dev);

	dev->cfg       = *cfg;
	dev->hw_inited = 0U;

	if (cfg->high_speed != 0U)
	{
#ifdef CH32V30x_D8C
		/* USBHS PHY 需先配 HSE 参考与 4MHz 基准再激活内部 PLL (此处不开 NVIC, 留给 irq_enable) */
		RCC_USBHSPLLCLKConfig(RCC_HSBHSPLLCLKSource_HSE);
		RCC_USBHSConfig(RCC_USBPLL_Div2);
		RCC_USBHSPLLCKREFCLKConfig(RCC_USBHSPLLCKREFCLK_4M);
		RCC_USBHSPHYPLLALIVEcmd(ENABLE);
		RCC_AHBPeriphClockCmd(RCC_AHBPeriph_USBHS, ENABLE);
#else
		return MINI_ERR_NOTSUPP;
#endif
	}
	else
	{
		/* USBFS 固定需要 48MHz 时钟, 按当前系统主频选 PLL 分频 */
		if (SystemCoreClock == 48000000U)
			RCC_USBFSCLKConfig(RCC_USBFSCLKSource_PLLCLK_Div1);
		else if (SystemCoreClock == 96000000U)
			RCC_USBFSCLKConfig(RCC_USBFSCLKSource_PLLCLK_Div2);
		else
			RCC_USBFSCLKConfig(RCC_USBFSCLKSource_PLLCLK_Div3);

		RCC_USBCLK48MConfig(RCC_USBCLK48MCLKSource_PLLCLK);
		RCC_AHBPeriphClockCmd(RCC_AHBPeriph_USBFS, ENABLE);
	}

	/* 仅当 DTS 显式配置了 D+/D- 引脚时才操作 GPIO (CH32 专用 USB PHY 引脚 port=0 跳过) */
	usb_pin_apply(&cfg->dp);
	usb_pin_apply(&cfg->dm);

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
		if (dev->cfg.high_speed != 0U)
		{
#ifdef CH32V30x_D8C
			RCC_AHBPeriphClockCmd(RCC_AHBPeriph_USBHS, DISABLE);
			RCC_USBHSPHYPLLALIVEcmd(DISABLE);
#endif
		}
		else
		{
			RCC_AHBPeriphClockCmd(RCC_AHBPeriph_USBFS, DISABLE);
		}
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
	if (dev == NULL)
		return MINI_ERR_INVAL;

	if (dev->cfg.irqn >= 0)
		NVIC_EnableIRQ((IRQn_Type)dev->cfg.irqn);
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
	if (dev == NULL)
		return MINI_ERR_INVAL;

	if (dev->cfg.irqn >= 0)
		NVIC_DisableIRQ((IRQn_Type)dev->cfg.irqn);
	return MINI_OK;
}

#endif /* CONFIG_USB */
