/**
 * @file arch_tick_port.c
 * @brief 自定义系统节拍源强覆盖模板 (按需复制到 <proj>/hal/arch_tick_port.c)
 * @note  适用场景:
 *        - RISC-V 芯片不想在 DTS 配 chosen { scheduler-tim }，而想直接用芯片自带的 mtime / 64 位 SysTick
 *        - Cortex-M 芯片想把 SysTick 留给厂商 HAL，改用指定硬件定时器作系统节拍
 *        若走 DTS chosen { scheduler-tim } 或 Cortex-M 默认 SysTick，可删除本文件。
 * @note  hal/CMakeLists.txt 的 glob 只收 hal_*.c, 本文件默认不参与构建 ——
 *        否则它的强符号会顶掉 arch_tick.c 的默认 SysTick 实现, 让节拍直接失效。
 *        确实要用时, 手动把 arch_tick_port.c 加进 board_hal 的源列表。
 */

#include "mini_arch.h"
#include "status.h"

mt_err_t arch_tick_init(uint32_t tick_hz)
{
	if (tick_hz == 0U)
		return MINI_ERR_INVAL;

	/* TODO: 按 tick_hz 配置并启动硬件节拍定时器, 使能中断;
	 *       中断入口内调用 arch_tick_irq_handler(). */
	return MINI_ERR_NOTSUPP;
}

mt_err_t arch_tick_deinit(void)
{
	/* TODO: 停止硬件节拍定时器并关闭对应中断 */
	return MINI_OK;
}
