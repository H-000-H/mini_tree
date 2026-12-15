/**
 * @file main.c
 * @brief 新项目主入口模板 — 复制到 <proj>/User/main.c
 * @note  方式 A (本模板): mini_tree_init() + mini_tree_start_with_schedule(),
 *        框架按后端自动接管调度 —— RTOS 切入首线程, 裸机启动 xtask 并进主循环。
 *        方式 B: 需要自写主循环时改用 mini_tree_init() + mini_tree_start(),
 *        然后自己 while (1) { mini_tree_system_loop(); }。
 *        两个入口都是 void, 失败路径由框架内部记录日志。
 */

#include "system_init.h"

int main(void)
{
	/* 板级时钟树 / 调试串口等初始化 (由板级提供, 非 mini-tree 职责) */
	/* board_clock_init(); */

	mini_tree_init();

	/* 此处可创建业务线程 / 信号量 / 队列, 或 event_bus_subscribe() */

	mini_tree_start_with_schedule();
}
