/**
 * @file st7789_regs.h
 * @author H-000-H
 * @brief ST7789 面板命令 / 时序常量 / 公共接口（避免 .c 内散落魔术字）
 * @note 有 CS / 无 CS 两个 compatible 入口（st7789_cs.c / st7789_nocs.c）
 * @note 共用本头声明的公共 probe/remove 实现（st7789_core.c）。
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#ifndef ST7789_REGS_H
#define ST7789_REGS_H

#include "device.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 面板命令 */
#define ST7789_REG_SWRESET 0x01U /**< 软件复位 */
#define ST7789_REG_SLPOUT 0x11U	 /**< 退出睡眠 */
#define ST7789_REG_NORON 0x13U	 /**< 正常显示模式 */
#define ST7789_REG_INVON 0x21U	 /**< 反转显示 */
#define ST7789_REG_DISPOFF 0x28U /**< 关闭显示 */
#define ST7789_REG_DISPON 0x29U	 /**< 打开显示 */
#define ST7789_REG_CASET 0x2AU	 /**< 列地址窗口 */
#define ST7789_REG_RASET 0x2BU	 /**< 行地址窗口 */
#define ST7789_REG_RAMWR 0x2CU	 /**< GRAM 写入 */
#define ST7789_REG_MADCTL 0x36U	 /**< 内存访问控制（旋转/镜像） */
#define ST7789_REG_COLMOD 0x3AU	 /**< 像素格式 */
#define ST7789_REG_RAMCTRL 0xB0U /**< RAM 控制（字节序） */

/* COLMOD / MADCTL 常用值 */
#define ST7789_COLMOD_16BIT 0x55U /**< RGB565 */
#define ST7789_RAMCTRL_BE0 0x00U  /**< 小端 */
#define ST7789_RAMCTRL_BE1 0xF0U  /**< 大端（RGB565 常用） */

/* 驱动内部缓冲 / 超时 */
#define ST7789_BLOCK_BUF_SIZE 512U    /**< 分块填充缓冲大小 (>1 行 RGB565: 240*2=480B, 省 1.5KB/屏) */
#define ST7789_DEFAULT_CHUNK 512U     /**< 默认单次 SPI 传输上限 */
#define ST7789_TIMEOUT_CMD_MS 100U    /**< 命令超时 */
#define ST7789_MAX_WIDTH 320	      /**< 面板最大宽度 */
#define ST7789_BL_ARR_FALLBACK 1023U  /**< 背光 ARR 回退值 */
#define ST7789_BL_CHANNEL_FALLBACK 1U /**< 背光 PWM 通道回退值 (DTS 未配 bl-channel 时) */
#define ST7789_BL_CHANNEL_MAX 4U      /**< 背光 PWM 通道上限 (hal_tim_pwm_update 只认 1..4) */

/**
 * @brief ST7789 公共 probe
 * @param[in] pdev device 指针
 * @param[in] require_nocs 非 0 时断言父 SPI client cs-pin < 0
 * @return MINI_OK 或 MINI_ERR_*
 */
mt_err_t st7789_probe_common(struct device *pdev, int require_nocs);

/**
 * @brief ST7789 公共 remove（有 CS / 无 CS 共用）
 * @param[in] pdev device 指针
 * @return MINI_OK 或 MINI_ERR_*
 */
mt_err_t st7789_remove_common(struct device *pdev);

#ifdef __cplusplus
}
#endif

#endif /* ST7789_REGS_H */
