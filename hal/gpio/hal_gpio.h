/**
 * @file hal_gpio.h
 * @author H-000-H
 * @brief GPIO HAL 硬件直投层 (平台无关接口)
 * @note  约定: 返回 mt_err_t; 参数必须非空指针; 禁止 enum; 热路径配置尽量直投层完成
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#ifndef HAL_GPIO_H
#define HAL_GPIO_H

#include "compiler_compat.h"
#include "status.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*GPIO 电平与模式配置*/
/* -------------------------------------------------------------------------- */
#define HAL_GPIO_HIGH_LEVEL 1
#define HAL_GPIO_LOW_LEVEL 0

#ifndef HAL_GPIO_DEV_POOL_SIZE
#define HAL_GPIO_DEV_POOL_SIZE 32
#endif

/**
 * @brief GPIO 配置
 * @note 用于配置GPIO的电气特性
 */
struct hal_gpio_cfg {
	uint32_t mode;	      /**< 模式 */
	uint32_t pull;	      /**< 上拉/下拉 */
	uint32_t speed;	      /**< 速度 */
	uint32_t output_type; /**< 输出类型 */
	uint32_t af;	      /**< 复用功能 */
	uint32_t intr;	      /**< 中断类型 */
	uint32_t deinit_mode; /**< deinit 时恢复的引脚模式 (0=用安全复位值 LL_GPIO_MODE_ANALOG) */
	uint32_t deinit_pull; /**< deinit 时恢复的上下拉  (0=用安全复位值 LL_GPIO_PULL_NO) */
};
/* -------------------------------------------------------------------------- */

/**
 * @brief typedef 设备配置
 * @note  用于上层调用，避免重复定义(仅热路径可以使用该类型冷路径必须struct hal_x_cfg)
 */
typedef struct hal_gpio_cfg hal_gpio_config;

typedef struct hal_gpio_dev hal_gpio_dev_t;

/** @brief GPIO 外部中断回调 (ISR 上下文; 由板级 EXTI ISR 经 hal_gpio_irq_notify_isr 派发) */
typedef void (*hal_gpio_irq_cb_t)(hal_gpio_dev_t *pdev, void *user);

struct hal_gpio_dev {
	uintptr_t port; /**< 端口基地址 */
	uint32_t  pin; /**< 引脚 (LL_GPIO_PIN_x 复合值，如 STM32F1 为 32 位复合值放不进 uint16_t) */
	uint32_t  clk_bus;	 /**< 时钟总线/RCC位 */
	hal_gpio_config cfg;	 /**< 配置 */
	bool		is_used; /**< 运行时激活状态 (VFS probe 置 true) */
	hal_gpio_irq_cb_t irq_cb;   /**< 外部中断回调 (ISR 上下文) */
	void		 *irq_user; /**< 外部中断回调用户数据 */
};
/* -------------------------------------------------------------------------- */

/*fast path (实现在 hal_gpio_*.c, 零分支零查表)*/
/* -------------------------------------------------------------------------- */
/**
 * @brief 快路径: 设置 GPIO 输出电平
 * @param[in] pdev   GPIO 对象指针
 * @param[in] level 目标电平 (1=高, 0=低)
 * @return 成功返回 MINI_OK, pdev 为空返回 MINI_ERR_INVAL
 */
mt_err_t MINI_WARN_UNUSED_RESULT hal_gpio_fast_set_level(hal_gpio_dev_t *pdev, int level);

/**
 * @brief 快路径: 读取 GPIO 当前输入/输出引脚的实际电平状态
 * @param[in] pdev       GPIO 对象指针
 * @param[out] level_out 用于回传电平的指针 (1=高, 0=低)
 * @return 成功返回 MINI_OK, pdev 或 level_out 为空返回 MINI_ERR_INVAL
 */
mt_err_t MINI_WARN_UNUSED_RESULT hal_gpio_fast_get_level(hal_gpio_dev_t *pdev, int *level_out);

/**
 * @brief 快路径: 翻转 GPIO 输出电平
 * @param[in] pdev GPIO 对象指针
 * @return 成功返回 MINI_OK, pdev 为空返回 MINI_ERR_INVAL
 */
mt_err_t MINI_WARN_UNUSED_RESULT hal_gpio_fast_toggle(hal_gpio_dev_t *pdev);
/* -------------------------------------------------------------------------- */

/*HAL API (基于对象指针)*/
/* -------------------------------------------------------------------------- */
/**
 * @brief GPIO 初始化
 * @param[in] pdev GPIO 对象指针
 * @return 成功返回 MINI_OK, pdev 或内部配置为空返回 MINI_ERR_INVAL
 */
mt_err_t MINI_WARN_UNUSED_RESULT hal_gpio_init(hal_gpio_dev_t *pdev);

/**
 * @brief GPIO 释放
 * @param[in] pdev GPIO 对象指针
 * @return 成功返回 MINI_OK, pdev 为空返回 MINI_ERR_INVAL
 */
mt_err_t MINI_WARN_UNUSED_RESULT hal_gpio_deinit(hal_gpio_dev_t *pdev);

/**
 * @brief GPIO 设置模式
 * @param[in] pdev GPIO 对象指针
 * @param[in] mode 模式宏值 (如 LL_GPIO_MODE_OUTPUT)
 * @return 成功返回 MINI_OK
 */
mt_err_t MINI_WARN_UNUSED_RESULT hal_gpio_set_mode(hal_gpio_dev_t *pdev, uint32_t mode);

/**
 * @brief GPIO 获取当前模式
 * @param[in] pdev GPIO 对象指针
 * @param[in] mode 用于回传当前模式宏值的指针
 * @return 成功返回 MINI_OK
 */
mt_err_t MINI_WARN_UNUSED_RESULT hal_gpio_get_mode(hal_gpio_dev_t *pdev, uint32_t *mode);

/**
 * @brief GPIO 设置上拉/下拉
 * @param[in] pdev GPIO 对象指针
 * @param[in] pull 上拉/下拉宏值 (如 LL_GPIO_PULL_UP)
 * @return 成功返回 MINI_OK
 */
mt_err_t MINI_WARN_UNUSED_RESULT hal_gpio_set_pull(hal_gpio_dev_t *pdev, uint32_t pull);

/**
 * @brief GPIO 获取当前上拉/下拉配置
 * @param[in] pdev GPIO 对象指针
 * @param[in] pull 用于回传上拉/下拉宏值的指针
 * @return 成功返回 MINI_OK
 */
mt_err_t MINI_WARN_UNUSED_RESULT hal_gpio_get_pull(hal_gpio_dev_t *pdev, uint32_t *pull);

/**
 * @brief GPIO 设置速度
 * @param[in] pdev GPIO 对象指针
 * @param[in] speed 速度宏值 (如 LL_GPIO_SPEED_FREQ_HIGH)
 * @return 成功返回 MINI_OK
 */
mt_err_t MINI_WARN_UNUSED_RESULT hal_gpio_set_speed(hal_gpio_dev_t *pdev, uint32_t speed);

/**
 * @brief GPIO 获取当前速度配置
 * @param[in] pdev GPIO 对象指针
 * @param[in] speed 用于回传速度宏值的指针
 * @return 成功返回 MINI_OK
 */
mt_err_t MINI_WARN_UNUSED_RESULT hal_gpio_get_speed(hal_gpio_dev_t *pdev, uint32_t *speed);

/**
 * @brief GPIO 设置输出类型
 * @param[in] pdev GPIO 对象指针
 * @param[out] output_type 输出类型宏值 (如 LL_GPIO_OUTPUT_PUSHPULL)
 * @return 成功返回 MINI_OK
 */
mt_err_t MINI_WARN_UNUSED_RESULT hal_gpio_set_output_type(hal_gpio_dev_t *pdev,
							  uint32_t	  output_type);

/**
 * @brief GPIO 获取当前输出类型配置
 * @param[in] pdev GPIO 对象指针
 * @param[out] output_type 用于回传输出类型宏值的指针
 * @return 成功返回 MINI_OK
 */
mt_err_t MINI_WARN_UNUSED_RESULT hal_gpio_get_output_type(hal_gpio_dev_t *pdev,
							  uint32_t	 *output_type);

/**
 * @brief GPIO 设置复用功能寄存器值(AFR)
 * @param[in] pdev GPIO 对象指针
 * @param[in] af 复用功能宏值 (如 LL_GPIO_AF_1)
 * @note  设计备注: 仅适用于带独立单脚 AFR 的芯片 (如 STM32F4/H7);
 *        F1/CH32V307 为外设级 AFIO 重映射、ESP32 为 GPIO Matrix, 复用引脚通常应由对应外设
 *        (uart/spi/i2c/tim) 在 hw_open() 中按 pin_cfg.af 统一配置, 而非在通用 GPIO 运行期单独切换。
 * @return 成功返回 MINI_OK
 */
mt_err_t MINI_WARN_UNUSED_RESULT hal_gpio_set_af(hal_gpio_dev_t *pdev, uint32_t af);

/**
 * @brief GPIO 获取当前引脚的复用功能寄存器值(AFR)
 * @param[in] pdev GPIO 对象指针
 * @param[in] af 用于回传复用功能宏值的指针
 * @return 成功返回 MINI_OK
 */
mt_err_t MINI_WARN_UNUSED_RESULT hal_gpio_get_af(hal_gpio_dev_t *pdev, uint32_t *af);

/**
 * @brief GPIO 设置复用功能并自动将引脚切换为复用模式
 * @param[in] pdev GPIO 对象指针
 * @param[in] af 复用功能宏值
 * @return 成功返回 MINI_OK
 */
mt_err_t MINI_WARN_UNUSED_RESULT hal_gpio_set_af_mode(hal_gpio_dev_t *pdev, uint32_t af);

/**
 * @brief 使能或禁用 GPIO 引脚外部中断 (板级实现负责 EXTI/NVIC 配置)
 * @param[in] pdev   GPIO 对象指针
 * @param[in] enable true=使能, false=禁用
 * @return 成功返回 MINI_OK, 不支持返回 MINI_ERR_NOTSUPP
 */
mt_err_t MINI_WARN_UNUSED_RESULT hal_gpio_irq_enable(hal_gpio_dev_t *pdev, bool enable);

/**
 * @brief 注册 GPIO 外部中断回调
 * @param[in] pdev GPIO 对象指针
 * @param[in] cb   回调函数 (ISR 上下文, NULL 表示清除)
 * @param[in] user 回调用户数据
 * @return 成功返回 MINI_OK, pdev 为空返回 MINI_ERR_INVAL
 */
MINI_STATIC_INLINE mt_err_t hal_gpio_set_irq_callback(hal_gpio_dev_t   *pdev,
						      hal_gpio_irq_cb_t cb, void *user)
{
	if (!pdev)
		return MINI_ERR_INVAL;
	pdev->irq_cb   = cb;
	pdev->irq_user = user;
	return MINI_OK;
}

/**
 * @brief 供板级 EXTI ISR 在清完硬件中断标志后调用, 派发已注册回调
 * @param[in] pdev GPIO 对象指针
 */
MINI_STATIC_INLINE void hal_gpio_irq_notify_isr(hal_gpio_dev_t *pdev)
{
	if (pdev && pdev->irq_cb)
		pdev->irq_cb(pdev, pdev->irq_user);
}
/* -------------------------------------------------------------------------- */

#ifdef __cplusplus
}
#endif
#endif /* HAL_GPIO_H */