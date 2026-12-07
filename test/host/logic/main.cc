/**
 * @file main.cc
 * @brief 纯逻辑 / 生命周期 host 压测统一入口
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "check.hh"

#include <cstdio>

int run_buffer_tests();
int run_slot_tests();
int run_work_queue_tests();

int main()
{
	std::printf("== logic / lifecycle host stress ==\n");
	run_buffer_tests();
	run_slot_tests();
	run_work_queue_tests();
	return hosttest::summary("logic");
}
