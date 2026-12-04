/**
 * @copyright SPDX-License-Identifier: Apache-2.0
 * @author H-000-H
 * @file mini_log_port.h
 * @brief mini-log 故障日志的移植接口.
 */
#ifndef MINI_LOG_PORT_H
#define MINI_LOG_PORT_H

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief 故障处理时的单字符输出函数（通常是 UART putc）.
 */
typedef void (*mini_log_putc_fn_t)(char c);

/**
 * @brief 由汇编导出的函数指针槽, 初值 NULL.
 * @note  未注册时故障处理会直接丢弃输出, 不会跑飞.
 */
extern mini_log_putc_fn_t volatile mini_log_putc_hook;

/**
 * @brief 注册故障日志的单字符输出函数.
 * @param fn 例如 void uart_putc(char c); 传 NULL 表示关闭输出.
 */
void mini_log_set_putc(mini_log_putc_fn_t fn);

#ifdef __cplusplus
}
#endif

#endif /* MINI_LOG_PORT_H */
