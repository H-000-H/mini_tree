/**
 * @file hal_gpio.c
 * @brief CH32V307 GPIO HAL (F1 型每脚 4bit 配置, 基于 WCH SPL ch32v30x_gpio)
 * @note  CH32V307 移植要点:
 *        - 无独立 AFR: 复用由 AF_PP/AF_OD + GPIO_PinRemapConfig(af) 完成 (af 非 0 时自动开 AFIO 时钟)
 *        - 单脚 deinit 不调 GPIO_DeInit (会复位整口), 改为 GPIO_Init(..., deinit_mode/GPIO_Mode_AIN)
 *        - F1 型上下拉属输入模式一部分: 输出模式下 set_pull 只更新缓存不改方向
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

#include "ch32v30x_gpio.h"
#include "ch32v30x_rcc.h"
#include "status.h"

/* -------------------------------------------------------------------------- */
/* 内部辅助                                                                    */
/* -------------------------------------------------------------------------- */

#define GPIO_CFG_FIELD_MASK (GPIO_CFGLR_MODE0 | GPIO_CFGLR_CNF0)
#define GPIO_CFG_FIELD_BITS 4U
#define GPIO_CFG_PINS_PER_REG 8U

/* 判断 GPIOMode 是否为输出类 (含复用输出) */
static bool gpio_mode_is_output(uint32_t mode)
{
	switch ((GPIOMode_TypeDef)mode)
	{
	case GPIO_Mode_Out_PP:
	case GPIO_Mode_Out_OD:
	case GPIO_Mode_AF_PP:
	case GPIO_Mode_AF_OD:
		return true;
	default:
		return false;
	}
}

/* 判断 GPIOMode 是否为复用输出类 */
static bool gpio_mode_is_af(uint32_t mode)
{
	switch ((GPIOMode_TypeDef)mode)
	{
	case GPIO_Mode_AF_PP:
	case GPIO_Mode_AF_OD:
		return true;
	default:
		return false;
	}
}

/* 将缓存的 mode/speed 写入目标引脚 */
static void gpio_apply_cfg(const hal_gpio_dev_t *pdev)
{
	GPIO_InitTypeDef init;

	GPIO_StructInit(&init);
	init.GPIO_Pin  = (uint16_t)pdev->pin;
	init.GPIO_Mode = (GPIOMode_TypeDef)pdev->cfg.mode;
	/* gpio-speed 是可选属性 (缺省 0), 0 视为未配置, 保底 50MHz */
	init.GPIO_Speed =
		(pdev->cfg.speed != 0U) ? (GPIOSpeed_TypeDef)pdev->cfg.speed : GPIO_Speed_50MHz;
	GPIO_Init((GPIO_TypeDef *)pdev->port, &init);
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
	if (pdev == NULL)
		return MINI_ERR_INVAL;

	GPIO_WriteBit((GPIO_TypeDef *)pdev->port, (uint16_t)pdev->pin,
		      (level != HAL_GPIO_LOW_LEVEL) ? Bit_SET : Bit_RESET);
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
	if ((pdev == NULL) || (level_out == NULL))
		return MINI_ERR_INVAL;

	*level_out = (GPIO_ReadInputDataBit((GPIO_TypeDef *)pdev->port, (uint16_t)pdev->pin) !=
		      (uint8_t)Bit_RESET)
			     ? HAL_GPIO_HIGH_LEVEL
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
	uint16_t      pin;
	BitAction     next;

	if (pdev == NULL)
		return MINI_ERR_INVAL;

	port = (GPIO_TypeDef *)pdev->port;
	pin  = (uint16_t)pdev->pin;
	next = (GPIO_ReadOutputDataBit(port, pin) != (uint8_t)Bit_RESET) ? Bit_RESET : Bit_SET;
	GPIO_WriteBit(port, pin, next);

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
	if ((pdev == NULL) || !pdev->is_used || (pdev->port == 0U) || (pdev->pin == 0U) ||
	    (pdev->clk_bus == 0U))
		return MINI_ERR_INVAL;

	RCC_APB2PeriphClockCmd(pdev->clk_bus, ENABLE);

	gpio_apply_cfg(pdev);

	if (pdev->cfg.af != 0U)
	{
		RCC_APB2PeriphClockCmd(RCC_APB2Periph_AFIO, ENABLE);
		GPIO_PinRemapConfig(pdev->cfg.af, ENABLE);
	}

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
	GPIO_InitTypeDef init;

	if ((pdev == NULL) || !pdev->is_used || (pdev->port == 0U) || (pdev->pin == 0U))
		return MINI_ERR_INVAL;

	/* 只复原目标引脚: 未配 deinit_mode 时回到 GPIO_Mode_AIN (0) 安全态 */
	GPIO_StructInit(&init);
	init.GPIO_Pin  = (uint16_t)pdev->pin;
	init.GPIO_Mode = (pdev->cfg.deinit_mode != 0U) ? (GPIOMode_TypeDef)pdev->cfg.deinit_mode
						       : GPIO_Mode_AIN;
	GPIO_Init((GPIO_TypeDef *)pdev->port, &init);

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
	if ((pdev == NULL) || !pdev->is_used)
		return MINI_ERR_INVAL;

	pdev->cfg.mode = mode;
	gpio_apply_cfg(pdev);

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
	uint32_t      index;
	uint32_t      reg_val;
	uint32_t      field;
	uint32_t      mode_bits;
	uint32_t      cnf_bits;

	if ((pdev == NULL) || (mode == NULL) || (pdev->port == 0U) || (pdev->pin == 0U))
		return MINI_ERR_INVAL;

	port  = (GPIO_TypeDef *)pdev->port;
	index = mini_ctz(pdev->pin);

	if (index < GPIO_CFG_PINS_PER_REG)
	{
		reg_val = mini_reg_read32((uintptr_t)&port->CFGLR);
		field	= (reg_val >> (index * GPIO_CFG_FIELD_BITS)) & GPIO_CFG_FIELD_MASK;
	}
	else
	{
		reg_val = mini_reg_read32((uintptr_t)&port->CFGHR);
		field	= (reg_val >> ((index - GPIO_CFG_PINS_PER_REG) * GPIO_CFG_FIELD_BITS)) &
			  GPIO_CFG_FIELD_MASK;
	}

	mode_bits = field & GPIO_CFGLR_MODE0;
	cnf_bits  = field & GPIO_CFGLR_CNF0;

	if (mode_bits == 0U)
	{
		switch (cnf_bits)
		{
		case 0U:
			*mode = (uint32_t)GPIO_Mode_AIN;
			break;
		case GPIO_CFGLR_CNF0_0:
			*mode = (uint32_t)GPIO_Mode_IN_FLOATING;
			break;
		case GPIO_CFGLR_CNF0_1:
			*mode = ((mini_reg_read32((uintptr_t)&port->OUTDR) & pdev->pin) != 0U)
					? (uint32_t)GPIO_Mode_IPU
					: (uint32_t)GPIO_Mode_IPD;
			break;
		default:
			return MINI_ERR_INVAL;
		}
		return MINI_OK;
	}

	switch (cnf_bits)
	{
	case 0U:
		*mode = (uint32_t)GPIO_Mode_Out_PP;
		break;
	case GPIO_CFGLR_CNF0_0:
		*mode = (uint32_t)GPIO_Mode_Out_OD;
		break;
	case GPIO_CFGLR_CNF0_1:
		*mode = (uint32_t)GPIO_Mode_AF_PP;
		break;
	default:
		*mode = (uint32_t)GPIO_Mode_AF_OD;
		break;
	}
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
	GPIOMode_TypeDef mode;

	if ((pdev == NULL) || !pdev->is_used)
		return MINI_ERR_INVAL;

	switch ((GPIOMode_TypeDef)pull)
	{
	case GPIO_Mode_AIN:
	case GPIO_Mode_IN_FLOATING:
		mode = GPIO_Mode_IN_FLOATING;
		break;
	case GPIO_Mode_IPD:
		mode = GPIO_Mode_IPD;
		break;
	case GPIO_Mode_IPU:
		mode = GPIO_Mode_IPU;
		break;
	default:
		return MINI_ERR_INVAL;
	}

	pdev->cfg.pull = pull;

	/* F1 型上下拉属于输入模式的一部分: 输出模式不改变方向 */
	if (gpio_mode_is_output(pdev->cfg.mode))
		return MINI_OK;

	pdev->cfg.mode = (uint32_t)mode;
	gpio_apply_cfg(pdev);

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
	if ((pdev == NULL) || !pdev->is_used)
		return MINI_ERR_INVAL;

	pdev->cfg.speed = speed;

	/* 输入模式没有速度位, 只更新缓存 */
	if (!gpio_mode_is_output(pdev->cfg.mode))
		return MINI_OK;

	gpio_apply_cfg(pdev);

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
	if ((pdev == NULL) || !pdev->is_used)
		return MINI_ERR_INVAL;

	pdev->cfg.output_type = output_type;

	/* 输入模式没有输出类型语义 */
	if (!gpio_mode_is_output(pdev->cfg.mode))
		return MINI_ERR_NOTSUPP;

	/* 保留 GPIO/AF 类别, 只换推挽/开漏 */
	pdev->cfg.mode = gpio_mode_is_af(pdev->cfg.mode)
				 ? ((output_type != 0U) ? (uint32_t)GPIO_Mode_AF_OD
							: (uint32_t)GPIO_Mode_AF_PP)
				 : ((output_type != 0U) ? (uint32_t)GPIO_Mode_Out_OD
							: (uint32_t)GPIO_Mode_Out_PP);
	gpio_apply_cfg(pdev);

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

/* -------------------------------------------------------------------------- */
/* 复用功能: F1 型无 AFR, 引脚复用 = GPIO_Init(AF_PP/AF_OD),                    */
/* 重映射直接调厂家 GPIO_PinRemapConfig, af 传 GPIO_Remap_* 宏 (0=不重映射)    */
/* -------------------------------------------------------------------------- */

/**
 * @brief 设置复用功能 (AFR/重映射)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 或 !pdev->is_used 返回 MINI_ERR_INVAL; 正确写入低/高半区 AFR 或 AFIO 重映射寄存器并记录 pdev->cfg.af,
 *          确保与同端口其它引脚隔离。
 *        - 不应做: F1 型芯片调重映射前不得忘记使能 AFIO 时钟。
 */
mt_err_t hal_gpio_set_af(hal_gpio_dev_t *pdev, uint32_t af)
{
	if ((pdev == NULL) || !pdev->is_used)
		return MINI_ERR_INVAL;

	pdev->cfg.af = af;

	/* output_type 选推挽/开漏, 换来对应的复用模式 */
	pdev->cfg.mode = (pdev->cfg.output_type != 0U) ? (uint32_t)GPIO_Mode_AF_OD
						       : (uint32_t)GPIO_Mode_AF_PP;
	gpio_apply_cfg(pdev);

	/* 宏里的位域改 AFIO PCFR1/PCFR2, 需先使能 AFIO 时钟 */
	if (af != 0U)
	{
		RCC_APB2PeriphClockCmd(RCC_APB2Periph_AFIO, ENABLE);
		GPIO_PinRemapConfig(af, ENABLE);
	}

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
	/* F1 型没有独立的 AF 模式寄存器, 与 set_af 等价 */
	return hal_gpio_set_af(pdev, af);
}
