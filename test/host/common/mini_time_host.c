/**
 * @file mini_time_host.c
 * @brief host 侧 mini_time 实现（lifecycle / network 测试共用）
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#define _POSIX_C_SOURCE 200809L

#include "mini_time.h"

#include <time.h>

uint32_t mini_time_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint32_t)((uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u);
}

void mini_delay_ms(uint32_t ms)
{
	struct timespec ts;

	if (!ms)
		return;
	ts.tv_sec  = (time_t)(ms / 1000u);
	ts.tv_nsec = (long)(ms % 1000u) * 1000000L;
	nanosleep(&ts, NULL);
}
