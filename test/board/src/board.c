/**
 * @file board.c
 * @brief STM32H743 (Renode) 复位启动、中断向量表、串口控制台与 libc 桩
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "board.h"
#include "config.h"
#include "os_vectors.h"

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define REG32(addr) (*(volatile uint32_t *)(addr))

/* 裸机链接启用 -nostartfiles 时供 C++ 静态对象注册使用 */
void *__dso_handle = (void *)0;

/* --- RCC 时钟寄存器 --- */
#define RCC_BASE    0x58024400u
#define RCC_APB2ENR (RCC_BASE + 0xECu)
#define RCC_AHB4ENR (RCC_BASE + 0x100u)

/* --- USART1 寄存器 --- */
#define USART1_BASE 0x40011000u
#define USART1_CR1  (USART1_BASE + 0x00u)
#define USART1_BRR  (USART1_BASE + 0x0Cu)
#define USART1_ISR  (USART1_BASE + 0x1Cu)
#define USART1_TDR  (USART1_BASE + 0x28u)

#define USART_CR1_UE  (1u << 0)
#define USART_CR1_RE  (1u << 2)
#define USART_CR1_TE  (1u << 3)
#define USART_ISR_TXE (1u << 7)

/* --- Cortex-M7 系统控制块 --- */
#define SCB_CPACR 0xE000ED88u
#define SCB_CFSR  0xE000ED28u
#define SCB_HFSR  0xE000ED2Cu
#define SCB_MMFAR 0xE000ED34u
#define SCB_BFAR  0xE000ED38u

extern int      main(void);
extern uint32_t _estack, _sidata, _sdata, _edata, _sbss, _ebss;
extern uint32_t __test_heap_start, __test_heap_end;
extern void     __libc_init_array(void);

void _init(void)
{
}

void _fini(void)
{
}

void board_putc(char ch)
{
	/* 有界自旋防串口异常导致整轮仿真挂死 */
	for (uint32_t guard = 0u; guard < 200000u; ++guard) {
		if ((REG32(USART1_ISR) & USART_ISR_TXE) != 0u)
			break;
	}
	REG32(USART1_TDR) = (uint32_t)(uint8_t)ch;
}

void board_uart_init(void)
{
	REG32(RCC_APB2ENR) |= (1u << 4);
	REG32(RCC_AHB4ENR) |= (1u << 0);

	/* PA9 (TX) / PA10 (RX) 设为 AF7 */
	REG32(0x58020000u + 0x00u) &= ~((3u << 18) | (3u << 20));
	REG32(0x58020000u + 0x00u) |= ((2u << 18) | (2u << 20));
	REG32(0x58020000u + 0x20u) &= ~(0xFu << 4);
	REG32(0x58020000u + 0x20u) |= (0x7u << 4);

	REG32(USART1_BRR) = 0x6C8u; /* 200 MHz APB2 / 115200 */
	REG32(USART1_CR1) = (USART_CR1_UE | USART_CR1_TE | USART_CR1_RE);
}

void board_fpu_init(void)
{
	REG32(SCB_CPACR) |= (0xFu << 20);
	__asm volatile("dsb\n isb" ::: "memory");
}

/* --- newlib 系统调用桩 (与内核堆物理隔离) --- */
int _write(int fd, const char *buf, int len)
{
	(void)fd;
	for (int i = 0; i < len; ++i) {
		if (buf[i] == '\n')
			board_putc('\r');
		board_putc(buf[i]);
	}
	return len;
}

int _read(int fd, char *buf, int len)
{
	(void)fd;
	(void)buf;
	(void)len;
	return -1;
}

int _close(int fd)
{
	(void)fd;
	return -1;
}

int _lseek(int fd, int off, int whence)
{
	(void)fd;
	(void)off;
	(void)whence;
	return -1;
}

int _fstat(int fd, void *st)
{
	(void)fd;
	(void)st;
	return 0;
}

int _isatty(int fd)
{
	(void)fd;
	return 1;
}

int _getpid(void)
{
	return 1;
}

int _kill(int pid, int sig)
{
	(void)pid;
	(void)sig;
	return -1;
}

__attribute__((noreturn)) static void fault_loop(void)
{
	for (;;) {
	}
}

__attribute__((noreturn)) void _exit(int code)
{
	(void)code;
	fault_loop();
}

void *_sbrk(ptrdiff_t incr)
{
	static uintptr_t cursor = 0u;

	if (cursor == 0u)
		cursor = (uintptr_t)&__test_heap_start;
	if (incr < 0)
		return (void *)-1;
	if (cursor + (uintptr_t)incr > (uintptr_t)&__test_heap_end)
		return (void *)-1;

	void *ptr = (void *)cursor;
	cursor += (uintptr_t)incr;
	return ptr;
}

/* --- 异常与复位入口 --- */
void Fault_Handler(void)
{
	uint32_t msp = 0u;
	uint32_t psp = 0u;

	__asm volatile("mrs %0, msp" : "=r"(msp));
	__asm volatile("mrs %0, psp" : "=r"(psp));

	printf("\n[FAULT] pc=%08lx lr=%08lx cfsr=%08lx hfsr=%08lx\n"
	       "        mmfar=%08lx bfar=%08lx msp=%08lx psp=%08lx\n",
	       (unsigned long)((uint32_t *)msp)[6], (unsigned long)((uint32_t *)msp)[5],
	       (unsigned long)REG32(SCB_CFSR), (unsigned long)REG32(SCB_HFSR),
	       (unsigned long)REG32(SCB_MMFAR), (unsigned long)REG32(SCB_BFAR), (unsigned long)msp,
	       (unsigned long)psp);
	fault_loop();
}

void Default_Handler(void)
{
	printf("\n[IRQ] unhandled interrupt\n");
	fault_loop();
}

void Reset_Handler(void)
{
	uint32_t *src = &_sidata;
	uint32_t *dst = &_sdata;

	__asm volatile("mov sp, %0" ::"r"(&_estack));

	while (dst < &_edata)
		*dst++ = *src++;
	for (dst = &_sbss; dst < &_ebss; ++dst)
		*dst = 0u;

	board_fpu_init();
	board_uart_init();
	__libc_init_array();

	(void)main();
	fault_loop();
}

#define VEC_IRQ_COUNT 150u

__attribute__((section(".isr_vector"), used)) void (*const g_vectors[16 + VEC_IRQ_COUNT])(void) = {
	(void (*)(void))&_estack,
	Reset_Handler,
	Fault_Handler,
	Fault_Handler,
	Fault_Handler,
	Fault_Handler,
	Fault_Handler,
	0,
	0,
	0,
	0,
	MINI_OS_VEC_SVC,
	Default_Handler,
	0,
	MINI_OS_VEC_PENDSV,
	MINI_OS_VEC_SYSTICK,
	[16 ... (16 + VEC_IRQ_COUNT - 1)] = Default_Handler,
};

#if defined(CONFIG_OS_MINI_OS)
void mini_tree_platform_mismatch(const char *expect, uint32_t partno)
{
	printf("\n[mini-os] CPU mismatch: expected %s, got partno=0x%03lx\n", expect,
	       (unsigned long)partno);
	fault_loop();
}
#endif

#if defined(CONFIG_OS_RTTHREAD)
void rt_hw_board_init(void)
{
	REG32(0xE000E014u) = 480000u - 1u; /* SysTick LOAD (1 kHz) */
	REG32(0xE000E018u) = 0u;
}

void board_systick_start(void)
{
	REG32(0xE000E010u) = 0x7u; /* CLKSOURCE | TICKINT | ENABLE */
}
#endif
