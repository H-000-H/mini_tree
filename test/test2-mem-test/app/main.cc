#include "app-thread.hh"

#include "system_init.h"

int main(void)
{
	mini_tree_init();

	/* 在调度器启动前注册应用协程任务 (设备树与驱动已完成 probe) */
	app::register_thread();

	/* 启动调度器与裸机主循环 (xscheduler_start + mini_tree_system_loop) */
	mini_tree_start_with_schedule();

	for (;;) {
	}
}
