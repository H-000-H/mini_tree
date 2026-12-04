/**
 * @copyright SPDX-License-Identifier: Apache-2.0
 * @author H-000-H
 * @file mini_log_port.c
 * @brief mini-log 故障日志的移植接口实现.
 */
#include "mini_log_port.h"

void mini_log_set_putc(mini_log_putc_fn_t fn)
{
    mini_log_putc_hook = fn;
}
