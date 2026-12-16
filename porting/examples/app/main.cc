#include "app-thread.hh"
#include "system_init.h"

int main(void)
{
    mini_tree_init();

    /* 在调度器启动前创建应用线程 (此时设备树与驱动已完成 probe) */
    app::register_thread();

    /* 启动后端调度器 (FreeRTOS 等), 正常情况下不返回 */
    mini_tree_start_with_schedule();

    for (;;)
    {
    }
}
