/**
 * @file hal_gpio.c
 * @brief STM32F407ZGT6 GPIO HAL 强实现 (100% LL_GPIO)
 *
 * 严格遵循 mini_tree/hal/gpio/hal_gpio.c 平台内部约定:
 *   - fast_set_level / fast_toggle 走原子 BSRR 寄存器 (不改写 ODR 防中断竞态)。
 *   - init/deinit/set_* 校验 is_used，set_* 同步更新 pdev->cfg.*。
 *   - get_* 直接反读硬件寄存器且不阻拦 deinit 后查询 (deinit 后可验证模拟态)。
 *   - deinit 仅复位目标单脚，严禁整端口复位，也不破坏 pdev->cfg。
 *
 * +---------------------------------------------------------------------------------+
 * | VFS (vfs-gpio.c) DTS -> HAL 字段映射                                            |
 * +------+-------------------------------------+------------------------------------+
 * | 级别 | DTS 属性                            | HAL 配置字段                       |
 * +------+-------------------------------------+------------------------------------+
 * | 必选 | gpio-port / gpio-pin / gpio-clk     | pdev.{port,pin,clk_bus}            |
 * | 必选 | gpio-mode / gpio-pull               | cfg.{mode,pull}                    |
 * | 可选 | gpio-speed / gpio-otype / gpio-af   | cfg.{speed,output_type,af}         |
 * | 可选 | gpio-intr / gpio-deinit-{mode,pull} | cfg.{intr,deinit_mode,deinit_pull} |
 * | 可选 | default-level                       | VFS init 后自动设初始电平          |
 * +------+-------------------------------------+------------------------------------+
 */
#include "hal_gpio.h"

#include "f407_hal_common.h"
#include "stm32f4xx_ll_gpio.h"

MINI_STATIC_INLINE bool gpio_pin_valid(const hal_gpio_dev_t *pdev)
{
	return (pdev != NULL) && (pdev->port != 0U) && (pdev->pin != 0U) &&
	       ((pdev->pin & (pdev->pin - 1U)) == 0U) && (pdev->pin <= LL_GPIO_PIN_15);
}

/**
 * @brief 快路径设置 GPIO 输出电平
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 使用置位/清零寄存器 (如 BSRR/BSHR/BCR) 原子设置目标引脚电平, 不得影响同端口其它引脚。
 *        - 不应做: 不得使用 read-modify-write 改写整个 ODR/OUTDR (防中断并发竞争), 也不得在快路径做重初始化或查表。
 */
mt_err_t hal_gpio_fast_set_level(hal_gpio_dev_t *pdev, int level)
{
	if (!gpio_pin_valid(pdev))
	{
		return MINI_ERR_INVAL;
	}

	GPIO_TypeDef *gpiox = (GPIO_TypeDef *)pdev->port;
	if (level != 0)
	{
		LL_GPIO_SetOutputPin(gpiox, pdev->pin);
	}
	else
	{
		LL_GPIO_ResetOutputPin(gpiox, pdev->pin);
	}
	return MINI_OK;
}

/**
 * @brief 快路径读取 GPIO 当前电平
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 或 level_out==NULL 返回 MINI_ERR_INVAL; 从输入数据寄存器读取引脚状态并归一化为 1 (高) 或 0 (低)。
 *        - 不应做: 不得修改引脚方向或输出寄存器。
 */
mt_err_t hal_gpio_fast_get_level(hal_gpio_dev_t *pdev, int *level_out)
{
	if (!gpio_pin_valid(pdev) || !level_out)
	{
		return MINI_ERR_INVAL;
	}

	*level_out = (LL_GPIO_IsInputPinSet((GPIO_TypeDef *)pdev->port, pdev->pin) != 0U) ? 1 : 0;
	return MINI_OK;
}

/**
 * @brief 快路径翻转 GPIO 输出电平
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 读取当前输出锁存状态并原子翻转目标引脚, 不影响同端口其它引脚。
 *        - 不应做: 不得通过直接异或整个 ODR/OUTDR 寄存器实现 (非原子操作会与中断竞态)。
 */
mt_err_t hal_gpio_fast_toggle(hal_gpio_dev_t *pdev)
{
	if (!gpio_pin_valid(pdev))
	{
		return MINI_ERR_INVAL;
	}

	/* 读当前输出锁存并用 BSRR 原子翻转目标单脚，不影响同端口其他引脚 */
	GPIO_TypeDef *gpiox = (GPIO_TypeDef *)pdev->port;
	if (LL_GPIO_IsOutputPinSet(gpiox, pdev->pin) != 0U)
	{
		LL_GPIO_ResetOutputPin(gpiox, pdev->pin);
	}
	else
	{
		LL_GPIO_SetOutputPin(gpiox, pdev->pin);
	}
	return MINI_OK;
}

/**
 * @brief 初始化 GPIO 引脚并使能端口时钟 (vfs_gpio 首次 open 前会先置 is_used=true)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 或 !pdev->is_used 必须返回 MINI_ERR_INVAL; 开启对应端口时钟并按 pdev->cfg 配置模式/上下拉/速度/输出类型,
 *          仅在复用模式时写 AFR/重映射寄存器, 保持 pdev->is_used=true。
 *        - 不应做: 不得绕过 !pdev->is_used 守卫直接初始化未认领对象; 非复用模式不得随意覆盖无关引脚的复用/重映射位。
 */
mt_err_t hal_gpio_init(hal_gpio_dev_t *pdev)
{
	if (!gpio_pin_valid(pdev) || !pdev->is_used)
	{
		return MINI_ERR_INVAL;
	}

	f407_gpio_clk_enable(pdev->port, pdev->clk_bus);

	GPIO_TypeDef	   *gpiox = (GPIO_TypeDef *)pdev->port;
	LL_GPIO_InitTypeDef init;
	LL_GPIO_StructInit(&init);

	init.Pin	= pdev->pin;
	init.Mode	= pdev->cfg.mode;
	init.Pull	= pdev->cfg.pull;
	init.Speed	= pdev->cfg.speed;
	init.OutputType = pdev->cfg.output_type;
	init.Alternate	= (pdev->cfg.mode == LL_GPIO_MODE_ALTERNATE) ? pdev->cfg.af : LL_GPIO_AF_0;

	if (LL_GPIO_Init(gpiox, &init) != SUCCESS)
	{
		return MINI_ERR_INVAL;
	}

	pdev->is_used = true;
	return MINI_OK;
}

/**
 * @brief 反初始化 GPIO 单脚 (vfs_gpio 末次 close 时调用)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 或 !pdev->is_used 必须返回 MINI_ERR_INVAL (拒绝重复 deinit);
 *          仅将目标引脚硬件寄存器恢复为安全状态 (模拟输入或 cfg.deinit_mode/deinit_pull) 并置 pdev->is_used=false。
 *        - 不应做: 禁止调用整端口复位 (如 GPIO_DeInit 会影响同端口其它脚);
 *          不得破坏 pdev->cfg (VFS 末次 close 后再次 open 会重新置 is_used=true 并复用原 cfg 调 hal_gpio_init)。
 */
mt_err_t hal_gpio_deinit(hal_gpio_dev_t *pdev)
{
	if (!gpio_pin_valid(pdev) || !pdev->is_used)
	{
		return MINI_ERR_INVAL;
	}

	GPIO_TypeDef *gpiox = (GPIO_TypeDef *)pdev->port;
	uint32_t      rst_mode =
		(pdev->cfg.deinit_mode != 0U) ? pdev->cfg.deinit_mode : LL_GPIO_MODE_ANALOG;
	uint32_t rst_pull = (pdev->cfg.deinit_pull != 0U) ? pdev->cfg.deinit_pull : LL_GPIO_PULL_NO;

	LL_GPIO_SetPinMode(gpiox, pdev->pin, rst_mode);
	LL_GPIO_SetPinPull(gpiox, pdev->pin, rst_pull);
	pdev->is_used = false;
	return MINI_OK;
}

/**
 * @brief 运行期设置引脚模式
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 或 !pdev->is_used 返回 MINI_ERR_INVAL; 更新硬件模式寄存器并同步记录 pdev->cfg.mode。
 *        - 不应做: 不得修改同端口其它引脚的模式位。
 */
mt_err_t hal_gpio_set_mode(hal_gpio_dev_t *pdev, uint32_t mode)
{
	if (!gpio_pin_valid(pdev) || !pdev->is_used)
	{
		return MINI_ERR_INVAL;
	}

	LL_GPIO_SetPinMode((GPIO_TypeDef *)pdev->port, pdev->pin, mode);
	pdev->cfg.mode = mode;
	return MINI_OK;
}

/**
 * @brief 读取当前引脚模式
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 或 mode==NULL 返回 MINI_ERR_INVAL; 从硬件配置寄存器反读实际引脚模式 (deinit 后须能读出模拟态)。
 *        - 不应做: 不得仅返回 pdev->cfg.mode 缓存 (否则 deinit 不改 cfg.mode 时无法反映硬件已复位为模拟态)。
 */
mt_err_t hal_gpio_get_mode(hal_gpio_dev_t *pdev, uint32_t *mode)
{
	if (!gpio_pin_valid(pdev) || !mode)
	{
		return MINI_ERR_INVAL;
	}

	*mode = LL_GPIO_GetPinMode((GPIO_TypeDef *)pdev->port, pdev->pin);
	return MINI_OK;
}

/**
 * @brief 运行期设置上下拉
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 或 !pdev->is_used 返回 MINI_ERR_INVAL; 更新硬件上下拉配置及 pdev->cfg.pull。
 *        - 不应做: 在 F1 等上下拉与输入模式绑定的架构上, 当前为输出模式时不得强行改变引脚输出方向。
 */
mt_err_t hal_gpio_set_pull(hal_gpio_dev_t *pdev, uint32_t pull)
{
	if (!gpio_pin_valid(pdev) || !pdev->is_used)
	{
		return MINI_ERR_INVAL;
	}

	LL_GPIO_SetPinPull((GPIO_TypeDef *)pdev->port, pdev->pin, pull);
	pdev->cfg.pull = pull;
	return MINI_OK;
}

/**
 * @brief 读取当前上下拉配置
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 或 pull==NULL 返回 MINI_ERR_INVAL; 回传当前上下拉配置。
 *        - 不应做: 不得修改硬件寄存器。
 */
mt_err_t hal_gpio_get_pull(hal_gpio_dev_t *pdev, uint32_t *pull)
{
	if (!gpio_pin_valid(pdev) || !pull)
	{
		return MINI_ERR_INVAL;
	}

	*pull = LL_GPIO_GetPinPull((GPIO_TypeDef *)pdev->port, pdev->pin);
	return MINI_OK;
}

/**
 * @brief 运行期设置引脚速度
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 或 !pdev->is_used 返回 MINI_ERR_INVAL; 更新硬件速度位及 pdev->cfg.speed。
 *        - 不应做: 在无输入速度位的架构 (如 F1) 上, 当前为输入模式时不得误改输入模式配置。
 */
mt_err_t hal_gpio_set_speed(hal_gpio_dev_t *pdev, uint32_t speed)
{
	if (!gpio_pin_valid(pdev) || !pdev->is_used)
	{
		return MINI_ERR_INVAL;
	}

	LL_GPIO_SetPinSpeed((GPIO_TypeDef *)pdev->port, pdev->pin, speed);
	pdev->cfg.speed = speed;
	return MINI_OK;
}

/**
 * @brief 读取当前引脚速度配置
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 或 speed==NULL 返回 MINI_ERR_INVAL; 回传当前速度配置。
 *        - 不应做: 不得修改硬件寄存器。
 */
mt_err_t hal_gpio_get_speed(hal_gpio_dev_t *pdev, uint32_t *speed)
{
	if (!gpio_pin_valid(pdev) || !speed)
	{
		return MINI_ERR_INVAL;
	}

	*speed = LL_GPIO_GetPinSpeed((GPIO_TypeDef *)pdev->port, pdev->pin);
	return MINI_OK;
}

/**
 * @brief 运行期设置输出类型 (推挽/开漏)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 或 !pdev->is_used 返回 MINI_ERR_INVAL; 更新硬件推挽/开漏配置及 pdev->cfg.output_type。
 *        - 不应做: 不得破坏引脚原有的普通输出/复用输出类别, 也不得串扰同端口其它引脚。
 */
mt_err_t hal_gpio_set_output_type(hal_gpio_dev_t *pdev, uint32_t output_type)
{
	if (!gpio_pin_valid(pdev) || !pdev->is_used)
	{
		return MINI_ERR_INVAL;
	}

	LL_GPIO_SetPinOutputType((GPIO_TypeDef *)pdev->port, pdev->pin, output_type);
	pdev->cfg.output_type = output_type;
	return MINI_OK;
}

/**
 * @brief 读取当前输出类型配置
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 或 output_type==NULL 返回 MINI_ERR_INVAL; 回传当前输出类型。
 *        - 不应做: 不得修改硬件寄存器。
 */
mt_err_t hal_gpio_get_output_type(hal_gpio_dev_t *pdev, uint32_t *output_type)
{
	if (!gpio_pin_valid(pdev) || !output_type)
	{
		return MINI_ERR_INVAL;
	}

	*output_type = LL_GPIO_GetPinOutputType((GPIO_TypeDef *)pdev->port, pdev->pin);
	return MINI_OK;
}

/**
 * @brief 设置复用功能 (AFR/重映射)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 或 !pdev->is_used 返回 MINI_ERR_INVAL; 正确写入低/高半区 AFR 或 AFIO 重映射寄存器并记录 pdev->cfg.af,
 *          确保与同端口其它引脚隔离。
 *        - 不应做: F1 型芯片调重映射前不得忘记使能 AFIO 时钟。
 */
mt_err_t hal_gpio_set_af(hal_gpio_dev_t *pdev, uint32_t af)
{
	if (!gpio_pin_valid(pdev) || !pdev->is_used || af > 15U)
	{
		return MINI_ERR_INVAL;
	}

	GPIO_TypeDef *gpiox = (GPIO_TypeDef *)pdev->port;
	if (pdev->pin <= LL_GPIO_PIN_7)
	{
		LL_GPIO_SetAFPin_0_7(gpiox, pdev->pin, af);
	}
	else
	{
		LL_GPIO_SetAFPin_8_15(gpiox, pdev->pin, af);
	}
	pdev->cfg.af = af;
	return MINI_OK;
}

/**
 * @brief 读取当前复用功能配置
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 或 af==NULL 返回 MINI_ERR_INVAL; 回传当前复用编号/映射值。
 *        - 不应做: 不得修改硬件寄存器。
 */
mt_err_t hal_gpio_get_af(hal_gpio_dev_t *pdev, uint32_t *af)
{
	if (!gpio_pin_valid(pdev) || !af)
	{
		return MINI_ERR_INVAL;
	}

	GPIO_TypeDef *gpiox = (GPIO_TypeDef *)pdev->port;
	if (pdev->pin <= LL_GPIO_PIN_7)
	{
		*af = LL_GPIO_GetAFPin_0_7(gpiox, pdev->pin);
	}
	else
	{
		*af = LL_GPIO_GetAFPin_8_15(gpiox, pdev->pin);
	}
	return MINI_OK;
}

/**
 * @brief 设置复用功能并切换引脚为复用模式
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 或 !pdev->is_used 返回 MINI_ERR_INVAL; 同时写入复用配置并将引脚切换为 AF 模式,
 *          使 get_mode 读出 AF 模式、get_af 读出新 af 值。
 *        - 不应做: 不得只写 AFR 而遗漏模式切换。
 */
mt_err_t hal_gpio_set_af_mode(hal_gpio_dev_t *pdev, uint32_t af)
{
	mt_err_t ret = hal_gpio_set_af(pdev, af);
	if (ret != MINI_OK)
	{
		return ret;
	}

	LL_GPIO_SetPinMode((GPIO_TypeDef *)pdev->port, pdev->pin, LL_GPIO_MODE_ALTERNATE);
	pdev->cfg.mode = LL_GPIO_MODE_ALTERNATE;
	return MINI_OK;
}
