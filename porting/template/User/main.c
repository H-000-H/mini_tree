/**
 * @file main.c
 * @brief 新项目主入口模板 — 复制到 <proj>/User/main.c
 */

#include "system_init.h"

#ifdef CONFIG_OS_BARE
#include "xtask.h"
#endif

int main(void)
{
	/* 1. 芯片时钟树与底层基础外设初始化 (由板级提供) */
	/* board_clock_init(); */

	/* 2. mini-tree 初始化 (阶段 1: EventBus / 设备探测 / 驱动 probe) */
	if (mini_tree_pre_os_init() != MINI_OK) {
		while (1) {
		}
	}

	/* 3. 启动任务/调度器 (阶段 2) */
	if (mini_tree_start() != MINI_OK) {
		while (1) {
		}
	}

#ifdef CONFIG_OS_BARE
	/* 4. 裸机主循环: 推进时间片调度器、下半部队列与启动期看门狗喂狗 */
	while (1) {
		mini_tree_system_loop();
	}
#else
	/* RTOS 后端在 mini_tree_start() 内接管调度, 通常不会走到这里 */
	while (1) {
	}
#endif
}
