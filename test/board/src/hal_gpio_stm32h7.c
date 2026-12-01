/**
 * SPDX-License-Identifier: Apache-2.0
 * @brief STM32H7 GPIO 硬件直投实现
 * @note 全部走寄存器：MODER/OTYPER/OSPEEDR/PUPDR/IDR/ODR/BSRR/AFR，
 *       不引入厂商 SDK，Renode 与真机共用同一份代码
 * @note 端口基地址间隔 0x400，GPIOA 起于 AHB4 的 0x58020000；
 *       clk_bus 传的是时钟使能寄存器地址，位号由端口地址反推
 * @note 中断: 硬件 ISR 只 interrupt_virtual_dispatch(VIRQ(gpio,*))，业务在虚拟上下半部
 */
#include "hal_gpio.h"
#include "status.h"
#include "compiler_compat.h"

#define GPIO_PORT_SPAN  0x400u
#define GPIO_PORT_FIRST 0x58020000u

#define GPIO_MODER   0x00u
#define GPIO_OTYPER  0x04u
#define GPIO_OSPEEDR 0x08u
#define GPIO_PUPDR   0x0Cu
#define GPIO_IDR     0x10u
#define GPIO_ODR     0x14u
#define GPIO_BSRR    0x18u
#define GPIO_AFR0    0x20u

/* 模式直接用 STM32 的编码，省掉一层转换 */
#define GPIO_MODE_INPUT  0u
#define GPIO_MODE_OUTPUT 1u
#define GPIO_MODE_AF     2u
#define GPIO_MODE_ANALOG 3u

static inline volatile uint32_t* gpio_reg (uintptr_t base, uint32_t off)
{
    return (volatile uint32_t*)(base + off);
}

/* 位掩码里唯一那一位的位置，2 位宽字段要用 */
static inline uint32_t gpio_pin_index (uint32_t pin)
{
    uint32_t idx = 0;

    while ((pin > 1u) && (idx < 31u))
    {
        pin >>= 1;
        idx++;
    }
    return idx;
}

static inline void gpio_write_field2 (volatile uint32_t* r, uint32_t idx, uint32_t val)
{
    uint32_t shift = idx * 2u;

    *r = (*r & ~(3u << shift)) | ((val & 3u) << shift);
}

static inline uint32_t gpio_read_field2 (uint32_t r, uint32_t idx)
{
    return (r >> (idx * 2u)) & 3u;
}

/* 由端口基地址反推它在 AHB4ENR 里的位号，设备描述里不必再存一份 */
static inline uint32_t gpio_port_clock_bit (uintptr_t port)
{
    return ((uint32_t)port - GPIO_PORT_FIRST) / GPIO_PORT_SPAN;
}

static inline void gpio_port_clock_on (const hal_gpio_dev_t* pdev)
{
    if (pdev->clk_bus)
        *gpio_reg(pdev->clk_bus, 0u) |= (1u << gpio_port_clock_bit(pdev->port));
}

/*============================================================================*/
/* 快路径：单次寄存器写，无分支无查表                                          */
/*============================================================================*/

mt_err_t hal_gpio_fast_set_level (hal_gpio_dev_t* pdev, int level)
{
    if (!pdev)
        return MINI_ERR_INVAL;

    /* BSRR 一次写完成置位/清零，不需要读改写 */
    *gpio_reg(pdev->port, GPIO_BSRR) = (level != 0) ? pdev->pin : (pdev->pin << 16);
    return MINI_OK;
}

mt_err_t hal_gpio_fast_get_level (hal_gpio_dev_t* pdev, int* level_out)
{
    if (!pdev || !level_out)
        return MINI_ERR_INVAL;

    *level_out = (*gpio_reg(pdev->port, GPIO_IDR) & pdev->pin) ? 1 : 0;
    return MINI_OK;
}

mt_err_t hal_gpio_fast_toggle (hal_gpio_dev_t* pdev)
{
    if (!pdev)
        return MINI_ERR_INVAL;

    /* 输出状态看 ODR：IDR 是引脚实际电平，开漏被外部拉低时会不一致 */
    if (*gpio_reg(pdev->port, GPIO_ODR) & pdev->pin)
        *gpio_reg(pdev->port, GPIO_BSRR) = (pdev->pin << 16);
    else
        *gpio_reg(pdev->port, GPIO_BSRR) = pdev->pin;

    return MINI_OK;
}

/*============================================================================*/
/* 初始���与运行时控制                                                         */
/*============================================================================*/

mt_err_t hal_gpio_init (hal_gpio_dev_t* pdev)
{
    uint32_t idx;

    if (!pdev || !pdev->is_used)
        return MINI_ERR_INVAL;

    gpio_port_clock_on(pdev);
    idx = gpio_pin_index(pdev->pin);

    gpio_write_field2(gpio_reg(pdev->port, GPIO_MODER), idx, pdev->cfg.mode);
    gpio_write_field2(gpio_reg(pdev->port, GPIO_OSPEEDR), idx, pdev->cfg.speed);
    gpio_write_field2(gpio_reg(pdev->port, GPIO_PUPDR), idx, pdev->cfg.pull);

    if (pdev->cfg.output_type)
        *gpio_reg(pdev->port, GPIO_OTYPER) |= pdev->pin;
    else
        *gpio_reg(pdev->port, GPIO_OTYPER) &= ~pdev->pin;

    /* 只有复用模式才写 AFR，普通 IO 不碰 */
    if (pdev->cfg.mode == GPIO_MODE_AF)
    {
        uint32_t off   = GPIO_AFR0 + ((idx / 8u) * 4u);
        uint32_t shift = (idx % 8u) * 4u;

        *gpio_reg(pdev->port, off) =
            (*gpio_reg(pdev->port, off) & ~(0xFu << shift)) | ((pdev->cfg.af & 0xFu) << shift);
    }

    pdev->is_used = true;
    return MINI_OK;
}

mt_err_t hal_gpio_deinit (hal_gpio_dev_t* pdev)
{
    uint32_t idx;

    if (!pdev || !pdev->is_used)
        return MINI_ERR_INVAL;

    idx = gpio_pin_index(pdev->pin);

    /* 默认回模拟态：最省电且不会驱动外部，cfg 可覆盖 */
    gpio_write_field2(gpio_reg(pdev->port, GPIO_MODER), idx,
                      pdev->cfg.deinit_mode ? pdev->cfg.deinit_mode : GPIO_MODE_ANALOG);
    gpio_write_field2(gpio_reg(pdev->port, GPIO_PUPDR), idx, pdev->cfg.deinit_pull);

    pdev->is_used = false;
    return MINI_OK;
}

mt_err_t hal_gpio_set_mode (hal_gpio_dev_t* pdev, uint32_t mode)
{
    if (!pdev || !pdev->is_used)
        return MINI_ERR_INVAL;

    pdev->cfg.mode = mode;
    gpio_write_field2(gpio_reg(pdev->port, GPIO_MODER), gpio_pin_index(pdev->pin), mode);
    return MINI_OK;
}

mt_err_t hal_gpio_get_mode (hal_gpio_dev_t* pdev, uint32_t* mode)
{
    if (!pdev || !mode)
        return MINI_ERR_INVAL;

    *mode = gpio_read_field2(*gpio_reg(pdev->port, GPIO_MODER), gpio_pin_index(pdev->pin));
    return MINI_OK;
}

mt_err_t hal_gpio_set_pull (hal_gpio_dev_t* pdev, uint32_t pull)
{
    if (!pdev || !pdev->is_used)
        return MINI_ERR_INVAL;

    pdev->cfg.pull = pull;
    gpio_write_field2(gpio_reg(pdev->port, GPIO_PUPDR), gpio_pin_index(pdev->pin), pull);
    return MINI_OK;
}

mt_err_t hal_gpio_get_pull (hal_gpio_dev_t* pdev, uint32_t* pull)
{
    if (!pdev || !pull)
        return MINI_ERR_INVAL;

    *pull = gpio_read_field2(*gpio_reg(pdev->port, GPIO_PUPDR), gpio_pin_index(pdev->pin));
    return MINI_OK;
}

mt_err_t hal_gpio_set_speed (hal_gpio_dev_t* pdev, uint32_t speed)
{
    if (!pdev || !pdev->is_used)
        return MINI_ERR_INVAL;

    pdev->cfg.speed = speed;
    gpio_write_field2(gpio_reg(pdev->port, GPIO_OSPEEDR), gpio_pin_index(pdev->pin), speed);
    return MINI_OK;
}

mt_err_t hal_gpio_get_speed (hal_gpio_dev_t* pdev, uint32_t* speed)
{
    if (!pdev || !speed)
        return MINI_ERR_INVAL;

    *speed = gpio_read_field2(*gpio_reg(pdev->port, GPIO_OSPEEDR), gpio_pin_index(pdev->pin));
    return MINI_OK;
}

mt_err_t hal_gpio_set_output_type (hal_gpio_dev_t* pdev, uint32_t output_type)
{
    if (!pdev || !pdev->is_used)
        return MINI_ERR_INVAL;

    pdev->cfg.output_type = output_type;
    if (output_type)
        *gpio_reg(pdev->port, GPIO_OTYPER) |= pdev->pin;
    else
        *gpio_reg(pdev->port, GPIO_OTYPER) &= ~pdev->pin;

    return MINI_OK;
}

mt_err_t hal_gpio_get_output_type (hal_gpio_dev_t* pdev, uint32_t* output_type)
{
    if (!pdev || !output_type)
        return MINI_ERR_INVAL;

    *output_type = (*gpio_reg(pdev->port, GPIO_OTYPER) & pdev->pin) ? 1u : 0u;
    return MINI_OK;
}

mt_err_t hal_gpio_set_af (hal_gpio_dev_t* pdev, uint32_t af)
{
    uint32_t idx;
    uint32_t off;
    uint32_t shift;

    if (!pdev || !pdev->is_used)
        return MINI_ERR_INVAL;

    idx   = gpio_pin_index(pdev->pin);
    off   = GPIO_AFR0 + ((idx / 8u) * 4u);
    shift = (idx % 8u) * 4u;

    pdev->cfg.af = af;
    *gpio_reg(pdev->port, off) =
        (*gpio_reg(pdev->port, off) & ~(0xFu << shift)) | ((af & 0xFu) << shift);
    return MINI_OK;
}

mt_err_t hal_gpio_get_af (hal_gpio_dev_t* pdev, uint32_t* af)
{
    uint32_t idx;

    if (!pdev || !af)
        return MINI_ERR_INVAL;

    idx = gpio_pin_index(pdev->pin);
    *af = (*gpio_reg(pdev->port, GPIO_AFR0 + ((idx / 8u) * 4u)) >> ((idx % 8u) * 4u)) & 0xFu;
    return MINI_OK;
}

mt_err_t hal_gpio_set_af_mode (hal_gpio_dev_t* pdev, uint32_t af)
{
    if (!pdev || !pdev->is_used)
        return MINI_ERR_INVAL;

    MINI_IGNORE_RESULT(hal_gpio_set_af(pdev, af));
    return hal_gpio_set_mode(pdev, GPIO_MODE_AF);
}

/*============================================================================*/
/* 中断路由                                                                   */
/*============================================================================*/

/* EXTI 线到 NVIC 的映射属于中断层（DTS 里描述），这里只登记请求 */
mt_err_t hal_gpio_irq_enable (hal_gpio_dev_t* pdev)
{
    if (!pdev || !pdev->is_used)
        return MINI_ERR_INVAL;

    /* 槽位合法性由中断层在 register 时校验，这里只登记请求 */
    pdev->cfg.intr = 1u;
    return MINI_OK;
}

mt_err_t hal_gpio_irq_disable (hal_gpio_dev_t* pdev)
{
    if (!pdev || !pdev->is_used)
        return MINI_ERR_INVAL;

    pdev->cfg.intr = 0u;
    return MINI_OK;
}
