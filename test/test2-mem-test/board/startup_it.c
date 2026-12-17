#include "compiler_compat.h"
#include "mini_arch.h"
#include "mini_log_port.h"
#include <stddef.h>
#include <stdint.h>

#define RCC_APB2ENR 0x40021018u
#define USART1_BASE 0x40013800u
#define USART1_SR   (USART1_BASE + 0x00u)
#define USART1_DR   (USART1_BASE + 0x04u)
#define USART1_BRR  (USART1_BASE + 0x08u)
#define USART1_CR1  (USART1_BASE + 0x0Cu)
#define USART_SR_TXE (1u << 7)

extern int main(void);
extern uint32_t _estack, _sidata, _sdata, _edata, _sbss, _ebss;
extern uint32_t __test_heap_start, __test_heap_end;
extern void __libc_init_array(void);

void *_sbrk(ptrdiff_t incr)
{
	static uintptr_t cursor = 0u;
	if (cursor == 0u)
		cursor = (uintptr_t)&__test_heap_start;
	uintptr_t limit = (uintptr_t)&__test_heap_end;
	if (incr < 0)
		return (void *)-1;
	if ((uintptr_t)incr > (limit - cursor))
		return (void *)-1;
	void *ptr = (void *)cursor;
	cursor += (uintptr_t)incr;
	return ptr;
}

static void board_putc(char ch)
{
	for (uint32_t g = 0u; g < 100000u; ++g) {
		if ((mini_reg_read32(USART1_SR) & USART_SR_TXE) != 0u)
			break;
	}
	mini_reg_write32(USART1_DR, (uint32_t)(uint8_t)ch);
}

static void board_early_uart(void)
{
	mini_reg_set_bits(RCC_APB2ENR, (1u << 2) | (1u << 14));
	mini_reg_write32(USART1_BRR, 0x271u);
	mini_reg_write32(USART1_CR1, (1u << 13) | (1u << 3) | (1u << 2));
	mini_log_set_putc(board_putc);
	board_putc('!');
}

void Default_Handler(void)
{
	for (;;) {
		__asm volatile("wfi");
	}
}

/* 模拟厂商 startup.s 里的弱 SysTick_Handler 别名，验证 CONFIG_ARCH_CUSTOM_SYSTICK_HANDLER=y 不冲突 */
__asm(".weak VendorWeak_Dummy\n"
      ".thumb_set VendorWeak_Dummy, Default_Handler\n");

void SysTick_Handler(void)
{
	static int once = 0;
	if (!once) {
		once = 1;
		board_putc('*');
	}
	arch_tick_irq_handler();
}

void Reset_Handler(void)
{
	uint32_t *src = &_sidata;
	uint32_t *dst = &_sdata;

	__asm volatile("mov sp, %0" ::"r"(&_estack));
	mini_reg_write32(0xE000ED08u, 0x08000000u); /* SCB->VTOR */
	while (dst < &_edata)
		*dst++ = *src++;
	for (dst = &_sbss; dst < &_ebss; ++dst)
		*dst = 0u;

	board_early_uart();
	__libc_init_array();
	(void)main();
	for (;;) {
		__asm volatile("wfi");
	}
}

#define VEC_IRQ_COUNT 60u

__attribute__((section(".isr_vector"), used))
void (*const g_vectors[16 + VEC_IRQ_COUNT])(void) = {
	(void (*)(void))&_estack,
	Reset_Handler,
	Default_Handler,
	Default_Handler,
	Default_Handler,
	Default_Handler,
	Default_Handler,
	0, 0, 0, 0,
	Default_Handler,
	Default_Handler,
	0,
	Default_Handler,
	SysTick_Handler,
	[16 ... (16 + VEC_IRQ_COUNT - 1)] = Default_Handler,
};
