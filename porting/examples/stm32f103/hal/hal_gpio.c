/**
 * @file hal_gpio.c
 * @brief STM32F103C8T6 GPIO HAL (纯 LL 实现: stm32f1xx_ll_gpio.h)
 * @note  移植要点:
 *        - 引脚兼容 STM32F1 LL 复合值 (LL_GPIO_PIN_x) 与普通位掩码 (1U << n)
 *        - 快路径使用 LL_GPIO_SetOutputPin / ResetOutputPin (原子 BSRR/BRR), 零 ODR 竞态
 *        - 单脚 deinit 仅恢复目标脚到 deinit_mode (默认 LL_GPIO_MODE_ANALOG), 绝不复位整口
 *        - F1 上下拉与输入模式绑定, 速度位与输出模式绑定, 非对应模式只更新缓存不篡改方向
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

#include "f103_hal_common.h"
#include "status.h"

/* -------------------------------------------------------------------------- */
/* 内部辅助                                                                    */
/* -------------------------------------------------------------------------- */

static bool gpio_is_output_mode(uint32_t mode)
{
	return (mode == LL_GPIO_MODE_OUTPUT) || (mode == LL_GPIO_MODE_ALTERNATE);
}

static uint32_t gpio_resolve_speed(uint32_t speed)
{
	if ((speed == LL_GPIO_SPEED_FREQ_LOW) || (speed == LL_GPIO_SPEED_FREQ_MEDIUM) ||
	    (speed == LL_GPIO_SPEED_FREQ_HIGH))
		return speed;
	return LL_GPIO_SPEED_FREQ_HIGH;
}

static uint32_t gpio_resolve_otype(uint32_t otype)
{
	return (otype != 0U) ? LL_GPIO_OUTPUT_OPENDRAIN : LL_GPIO_OUTPUT_PUSHPULL;
}

static void gpio_apply_ll(const hal_gpio_dev_t *pdev)
{
	GPIO_TypeDef *port   = (GPIO_TypeDef *)pdev->port;
	uint32_t      ll_pin = f103_gpio_to_ll_pin(pdev->pin);
	uint32_t      mode   = pdev->cfg.mode;

	LL_GPIO_SetPinMode(port, ll_pin, mode);

	if (gpio_is_output_mode(mode))
	{
		LL_GPIO_SetPinSpeed(port, ll_pin, gpio_resolve_speed(pdev->cfg.speed));
		LL_GPIO_SetPinOutputType(port, ll_pin, gpio_resolve_otype(pdev->cfg.output_type));
	}
	else if (mode == LL_GPIO_MODE_INPUT)
	{
		LL_GPIO_SetPinPull(port, ll_pin,
				   (pdev->cfg.pull != 0U) ? LL_GPIO_PULL_UP : LL_GPIO_PULL_DOWN);
	}
}

/* -------------------------------------------------------------------------- */
/* fast path                                                                   */
/* -------------------------------------------------------------------------- */

/**
 * @brief 快路径设置 GPIO 输出电平
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 使用置位/清零寄存器 (如 BSRR/BSHR/BCR) 原子设置目标引脚电平, 不得影响同端口其它引脚。
 *        - 不应做: 不得使用 read-modify-write 改写整个 ODR/OUTDR (防中断并发竞争), 也不得在快路径做重初始化或查表。
 */
mt_err_t hal_gpio_fast_set_level(hal_gpio_dev_t *pdev, int level)
{
	GPIO_TypeDef *port;
	uint32_t      ll_pin;

	if ((pdev == NULL) || (pdev->port == 0U) || (pdev->pin == 0U))
		return MINI_ERR_INVAL;

	port   = (GPIO_TypeDef *)pdev->port;
	ll_pin = f103_gpio_to_ll_pin(pdev->pin);

	if (level != HAL_GPIO_LOW_LEVEL)
		LL_GPIO_SetOutputPin(port, ll_pin);
	else
		LL_GPIO_ResetOutputPin(port, ll_pin);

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
	GPIO_TypeDef *port;
	uint32_t      ll_pin;

	if ((pdev == NULL) || (level_out == NULL) || (pdev->port == 0U) || (pdev->pin == 0U))
		return MINI_ERR_INVAL;

	port	   = (GPIO_TypeDef *)pdev->port;
	ll_pin	   = f103_gpio_to_ll_pin(pdev->pin);
	*level_out = (LL_GPIO_IsInputPinSet(port, ll_pin) != 0U) ? HAL_GPIO_HIGH_LEVEL
								 : HAL_GPIO_LOW_LEVEL;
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
	GPIO_TypeDef *port;
	uint32_t      ll_pin;

	if ((pdev == NULL) || (pdev->port == 0U) || (pdev->pin == 0U))
		return MINI_ERR_INVAL;

	port   = (GPIO_TypeDef *)pdev->port;
	ll_pin = f103_gpio_to_ll_pin(pdev->pin);

	/* 读输出锁存后走 BSRR/BRR 原子翻转，避免 ODR 读-改-写与中断竞态 */
	if (LL_GPIO_IsOutputPinSet(port, ll_pin) != 0U)
		LL_GPIO_ResetOutputPin(port, ll_pin);
	else
		LL_GPIO_SetOutputPin(port, ll_pin);

	return MINI_OK;
}

/* -------------------------------------------------------------------------- */
/* 配置接口                                                                    */
/* -------------------------------------------------------------------------- */

/**
 * @brief 初始化 GPIO 引脚并使能端口时钟 (vfs_gpio 首次 open 前会先置 is_used=true)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 或 !pdev->is_used 必须返回 MINI_ERR_INVAL; 开启对应端口时钟并按 pdev->cfg 配置模式/上下拉/速度/输出类型,
 *          仅在复用模式时写 AFR/重映射寄存器, 保持 pdev->is_used=true。
 *        - 不应做: 不得绕过 !pdev->is_used 守卫直接初始化未认领对象; 非复用模式不得随意覆盖无关引脚的复用/重映射位。
 */
mt_err_t hal_gpio_init(hal_gpio_dev_t *pdev)
{
	if ((pdev == NULL) || !pdev->is_used || (pdev->port == 0U) || (pdev->pin == 0U))
		return MINI_ERR_INVAL;

	f103_gpio_enable_clk(pdev->port, pdev->clk_bus);
	gpio_apply_ll(pdev);

	if ((pdev->cfg.mode == LL_GPIO_MODE_ALTERNATE) && (pdev->cfg.af != 0U))
		f103_afio_apply_remap(pdev->cfg.af);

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
	GPIO_TypeDef *port;
	uint32_t      ll_pin;
	uint32_t      safe_mode;

	if ((pdev == NULL) || !pdev->is_used || (pdev->port == 0U) || (pdev->pin == 0U))
		return MINI_ERR_INVAL;

	port	  = (GPIO_TypeDef *)pdev->port;
	ll_pin	  = f103_gpio_to_ll_pin(pdev->pin);
	safe_mode = (pdev->cfg.deinit_mode != 0U) ? pdev->cfg.deinit_mode : LL_GPIO_MODE_ANALOG;

	LL_GPIO_SetPinMode(port, ll_pin, safe_mode);
	if (safe_mode == LL_GPIO_MODE_INPUT)
	{
		LL_GPIO_SetPinPull(port, ll_pin,
				   (pdev->cfg.deinit_pull != 0U) ? LL_GPIO_PULL_UP
								 : LL_GPIO_PULL_DOWN);
	}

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
	if ((pdev == NULL) || !pdev->is_used || (pdev->port == 0U) || (pdev->pin == 0U))
		return MINI_ERR_INVAL;

	pdev->cfg.mode = mode;
	gpio_apply_ll(pdev);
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
	GPIO_TypeDef *port;
	uint32_t      ll_pin;

	if ((pdev == NULL) || (mode == NULL) || (pdev->port == 0U) || (pdev->pin == 0U))
		return MINI_ERR_INVAL;

	port   = (GPIO_TypeDef *)pdev->port;
	ll_pin = f103_gpio_to_ll_pin(pdev->pin);
	*mode  = LL_GPIO_GetPinMode(port, ll_pin);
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
	GPIO_TypeDef *port;
	uint32_t      ll_pin;

	if ((pdev == NULL) || !pdev->is_used || (pdev->port == 0U) || (pdev->pin == 0U))
		return MINI_ERR_INVAL;

	pdev->cfg.pull = pull;

	/* F1 上下拉与输入模式绑定: 输出模式下仅更新缓存，不篡改输出方向 */
	if (gpio_is_output_mode(pdev->cfg.mode))
		return MINI_OK;

	port   = (GPIO_TypeDef *)pdev->port;
	ll_pin = f103_gpio_to_ll_pin(pdev->pin);
	if (pdev->cfg.mode == LL_GPIO_MODE_INPUT)
	{
		LL_GPIO_SetPinPull(port, ll_pin,
				   (pull != 0U) ? LL_GPIO_PULL_UP : LL_GPIO_PULL_DOWN);
	}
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
	if ((pdev == NULL) || (pull == NULL))
		return MINI_ERR_INVAL;

	*pull = pdev->cfg.pull;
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
	GPIO_TypeDef *port;
	uint32_t      ll_pin;

	if ((pdev == NULL) || !pdev->is_used || (pdev->port == 0U) || (pdev->pin == 0U))
		return MINI_ERR_INVAL;

	pdev->cfg.speed = speed;

	/* F1 输入模式无速度位，避免改写 MODE 位导致误切输出 */
	if (!gpio_is_output_mode(pdev->cfg.mode))
		return MINI_OK;

	port   = (GPIO_TypeDef *)pdev->port;
	ll_pin = f103_gpio_to_ll_pin(pdev->pin);
	LL_GPIO_SetPinSpeed(port, ll_pin, gpio_resolve_speed(speed));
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
	if ((pdev == NULL) || (speed == NULL))
		return MINI_ERR_INVAL;

	*speed = pdev->cfg.speed;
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
	GPIO_TypeDef *port;
	uint32_t      ll_pin;

	if ((pdev == NULL) || !pdev->is_used || (pdev->port == 0U) || (pdev->pin == 0U))
		return MINI_ERR_INVAL;

	pdev->cfg.output_type = output_type;
	if (!gpio_is_output_mode(pdev->cfg.mode))
		return MINI_ERR_NOTSUPP;

	port   = (GPIO_TypeDef *)pdev->port;
	ll_pin = f103_gpio_to_ll_pin(pdev->pin);
	LL_GPIO_SetPinOutputType(port, ll_pin, gpio_resolve_otype(output_type));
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
	if ((pdev == NULL) || (output_type == NULL))
		return MINI_ERR_INVAL;

	*output_type = pdev->cfg.output_type;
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
	if ((pdev == NULL) || !pdev->is_used || (pdev->port == 0U) || (pdev->pin == 0U))
		return MINI_ERR_INVAL;

	pdev->cfg.af = af;
	if (af != 0U)
		f103_afio_apply_remap(af);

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
	if ((pdev == NULL) || (af == NULL))
		return MINI_ERR_INVAL;

	*af = pdev->cfg.af;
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
	if ((pdev == NULL) || !pdev->is_used || (pdev->port == 0U) || (pdev->pin == 0U))
		return MINI_ERR_INVAL;

	pdev->cfg.af   = af;
	pdev->cfg.mode = LL_GPIO_MODE_ALTERNATE;
	gpio_apply_ll(pdev);
	if (af != 0U)
		f103_afio_apply_remap(af);

	return MINI_OK;
}
