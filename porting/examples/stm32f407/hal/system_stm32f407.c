/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file  system_stm32f407.c
 * @brief STM32F407ZGT6 系统初始化、ST HAL 时基桥接与异常/外设中断向量入口
 *
 * 约定 (mini_tree/porting/CHECKLIST.md §2):
 *   - 不定义 SysTick_Handler (由 mini_tree/arch/arm/cortex-m/arch_tick.c 或 OS 后端拥有)。
 *   - HAL_GetTick() 桥接到 mini_time_ms(), HAL_InitTick() 为空操作，保证 ST HAL_CAN/Flash
 *     与 mini_tree 共用同一时基而不争夺 SysTick。
 *   - NMI / HardFault 等异常保存故障帧并触发安全停机钩子。
 */
#include "config.h"
#include "f407_hal_common.h"
#include "hal_platform_safety.h"
#include "mini_time.h"
#include "stm32f4xx.h"
#include "stm32f4xx_hal.h"

#if defined(CONFIG_USB)
#include "hal_usb.h"
#endif

#if defined(CONFIG_OS_MINI_OS)
extern void pendsv_handler(void);
extern void svc_handler(void);
#endif

/* ---- CMSIS / ST LL 系统时钟全局变量 ---- */
uint32_t      SystemCoreClock	= 16000000U;
const uint8_t AHBPrescTable[16] = {0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 1U, 2U, 3U, 4U, 6U, 7U, 8U, 9U};
const uint8_t APBPrescTable[8]	= {0U, 0U, 0U, 0U, 1U, 2U, 3U, 4U};

/**
 * @brief 复位早期初始化 (startup_stm32f407xx.s 调用): 开启 FPU 协处理器
 */
void SystemInit(void)
{
#if (__FPU_PRESENT == 1) && (__FPU_USED == 1)
	SCB->CPACR |= ((3UL << (10U * 2U)) | (3UL << (11U * 2U)));
#endif
	SystemCoreClock = 16000000U;
}

/* ---- ST HAL 时基桥接 (供 HAL_CAN / ota-stm32f4 HAL_FLASH 使用) ---- */
uint32_t HAL_GetTick(void)
{
	return mini_time_ms();
}

HAL_StatusTypeDef HAL_InitTick(uint32_t TickPriority)
{
	(void)TickPriority;
	return HAL_OK;
}

/* ---- 异常现场存档 (GDB / Renode 故障定位) ---- */
volatile uint32_t g_fault_pc   = 0U;
volatile uint32_t g_fault_lr   = 0U;
volatile uint32_t g_fault_sp   = 0U;
volatile uint32_t g_fault_xpsr = 0U;
volatile uint32_t g_fault_cfsr = 0U;
volatile uint32_t g_fault_exc  = 0U;
volatile uint32_t g_fault_src  = 0U;

static void fault_save_and_halt(uint32_t exc_return, uint32_t src)
{
	const uint32_t		 sp    = ((exc_return & 0x4U) != 0U) ? __get_PSP() : __get_MSP();
	const volatile uint32_t *frame = (const volatile uint32_t *)(uintptr_t)sp;

	g_fault_src  = src;
	g_fault_exc  = exc_return;
	g_fault_sp   = sp;
	g_fault_lr   = frame[5];
	g_fault_pc   = frame[6];
	g_fault_xpsr = frame[7];
	g_fault_cfsr = SCB->CFSR;

	MINI_IGNORE_RESULT(hal_platform_critical_hardware_lock());
	__disable_irq();
	for (;;)
	{
		__NOP();
	}
}

void NMI_Handler(void)
{
	hal_platform_nmi_emergency_stamp();
	MINI_IGNORE_RESULT(hal_platform_critical_hardware_lock());
	__disable_irq();
	for (;;)
	{
		__NOP();
	}
}

void HardFault_Handler(void)
{
	uint32_t lr;
	__asm__ volatile("mov %0, lr" : "=r"(lr));
	fault_save_and_halt(lr, 1U);
}

void UsageFault_Handler(void)
{
	uint32_t lr;
	__asm__ volatile("mov %0, lr" : "=r"(lr));
	fault_save_and_halt(lr, 2U);
}

void BusFault_Handler(void)
{
	uint32_t lr;
	__asm__ volatile("mov %0, lr" : "=r"(lr));
	fault_save_and_halt(lr, 3U);
}

void MemManage_Handler(void)
{
	uint32_t lr;
	__asm__ volatile("mov %0, lr" : "=r"(lr));
	fault_save_and_halt(lr, 4U);
}

#if defined(CONFIG_OS_MINI_OS)
void PendSV_Handler(void)
{
	pendsv_handler();
}

void SVC_Handler(void)
{
	svc_handler();
}
#endif

/* ---- 外设中断向量转发 ---- */
MINI_WEAK void f407_uart_irq_dispatch(uintptr_t uart_base)
{
	(void)uart_base;
}

MINI_WEAK void f407_rtc_alarm_irq_dispatch(void)
{
}

MINI_WEAK void f407_eth_irq_dispatch(void)
{
}

void USART1_IRQHandler(void)
{
	f407_uart_irq_dispatch(USART1_BASE);
}
void USART2_IRQHandler(void)
{
	f407_uart_irq_dispatch(USART2_BASE);
}
void USART3_IRQHandler(void)
{
	f407_uart_irq_dispatch(USART3_BASE);
}
void UART4_IRQHandler(void)
{
	f407_uart_irq_dispatch(UART4_BASE);
}
void UART5_IRQHandler(void)
{
	f407_uart_irq_dispatch(UART5_BASE);
}
void USART6_IRQHandler(void)
{
	f407_uart_irq_dispatch(USART6_BASE);
}

void RTC_Alarm_IRQHandler(void)
{
	f407_rtc_alarm_irq_dispatch();
}

void ETH_IRQHandler(void)
{
	f407_eth_irq_dispatch();
}

#if defined(CONFIG_USB)
void OTG_FS_IRQHandler(void)
{
	hal_usb_irq_handler(0U);
}

void OTG_HS_IRQHandler(void)
{
	hal_usb_irq_handler(1U);
}
#endif
