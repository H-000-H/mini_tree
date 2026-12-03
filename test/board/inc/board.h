#ifndef TEST_BOARD_H
#define TEST_BOARD_H
/**
 * @file board.h
 * @brief STM32H743 (Renode) 测试板级硬件初始化与控制台接口
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#ifdef __cplusplus
extern "C" {
#endif

/** @brief 向控制台串口 (USART1) 发送单字节 */
void board_putc(char ch);

/** @brief 初始化 USART1 (PA9/PA10, 115200 8N1) 作为标准输出控制台 */
void board_uart_init(void);

/** @brief 使能 Cortex-M7 双精度 FPU 协处理器 (CP10/CP11) */
void board_fpu_init(void);

#ifdef __cplusplus
}
#endif

#endif /* TEST_BOARD_H */
