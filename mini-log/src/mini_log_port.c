/**
 * @copyright SPDX-License-Identifier: Apache-2.0
 * @author H-000-H
 * @file mini_log_port.c
 * @brief mini-log 故障日志的移植接口实现.
 */
#include "mini_log_port.h"

/* 弱定义兜底: 未链接 debug-screen-err-log-*.S 时避免 mini_log_set_putc 链接报错; 汇编强符号会覆盖此桩 */
__attribute__((weak)) mini_log_putc_fn_t volatile mini_log_putc_hook = (mini_log_putc_fn_t)0;

void mini_log_set_putc(mini_log_putc_fn_t fn)
{
    mini_log_putc_hook = fn;
}
