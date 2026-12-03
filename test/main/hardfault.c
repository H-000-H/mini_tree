/**
 * @file hardfault.c
 * @brief HardFault 黑匣子: 纯汇编抓取现场, 不依赖栈 (栈可能已坏)
 *
 * @note  异常入口时 MSP/PSP 可能已经是 0 (实测本固件有此问题), 不能调用
 *        C 函数或 printf。这里在 naked handler 里直接把寄存器写到 RAM 顶端
 *        的保留区 (0x2407FF00, 在 __test_heap_end 与 _estack 之间) —— 既不在
 *        .bss (复位不会清零), 也不在 heap (不会被踩)。崩溃后用 GDB 读:
 *          p *(struct fault_blackbox*)0x2407FF00
 */
#include <stdint.h>

/** 黑匣子布局: 全部 32-bit, 偏移固定, 汇编与 C 必须一致 */
struct fault_blackbox {
	uint32_t magic;        /* +0x00  0xDEADBEEF = 现场有效 */
	uint32_t msp;          /* +0x04 */
	uint32_t psp;          /* +0x08 */
	uint32_t exc_return;   /* +0x0C */
	uint32_t pc;           /* +0x10  异常帧 PC */
	uint32_t xpsr;         /* +0x14  异常帧 xPSR */
	uint32_t r0;           /* +0x18  异常帧 R0 */
	uint32_t r1;           /* +0x1C */
	uint32_t r2;           /* +0x20 */
	uint32_t r3;           /* +0x24 */
	uint32_t r12;          /* +0x28 */
	uint32_t lr_frame;     /* +0x2C */
	uint32_t stacked_sp;   /* +0x30  异常压栈前 SP */
	uint32_t cfsr;         /* +0x34  CFSR  0xE000ED28 */
	uint32_t hfsr;         /* +0x38  HFSR  0xE000ED2C */
	uint32_t mmfar;        /* +0x3C  MMFAR 0xE000ED34 */
	uint32_t bfar;         /* +0x40  BFAR  0xE000ED38 */
};

#define FAULT_BLACKBOX_ADDR 0x2407FF00u

volatile struct fault_blackbox *const g_fault_blackbox =
    (volatile struct fault_blackbox *)FAULT_BLACKBOX_ADDR;

/**
 * naked HardFault handler — 全程 r0-r3, 不 push/pop, 不调用函数。
 *
 * r0 = 黑匣子地址, r1 = EXC_RETURN, r2 = 异常帧基址, r3 = 临时
 */
__attribute__((naked, weak)) void HardFault_Handler(void)
{
	__asm__ volatile(
		"   ldr r0, =0x2407FF00                \n"
		"   mov r1, lr                         \n"
		"   tst r1, #4                         \n"
		"   ite eq                             \n"
		"   mrseq r2, msp                      \n"
		"   mrsne r2, psp                      \n"
		"   str r1, [r0, #12]                  \n"  /* exc_return */
		"   str r2, [r0, #48]                  \n"  /* stacked_sp */

		/* 异常帧 8 个寄存器 */
		"   ldr r3, [r2, #0]                   \n"
		"   str r3, [r0, #24]                  \n"  /* r0 */
		"   ldr r3, [r2, #4]                   \n"
		"   str r3, [r0, #28]                  \n"  /* r1 */
		"   ldr r3, [r2, #8]                   \n"
		"   str r3, [r0, #32]                  \n"  /* r2 */
		"   ldr r3, [r2, #12]                  \n"
		"   str r3, [r0, #36]                  \n"  /* r3 */
		"   ldr r3, [r2, #16]                  \n"
		"   str r3, [r0, #40]                  \n"  /* r12 */
		"   ldr r3, [r2, #20]                  \n"
		"   str r3, [r0, #44]                  \n"  /* lr_frame */
		"   ldr r3, [r2, #24]                  \n"
		"   str r3, [r0, #16]                  \n"  /* pc */
		"   ldr r3, [r2, #28]                  \n"
		"   str r3, [r0, #20]                  \n"  /* xpsr */

		/* 当前 MSP / PSP */
		"   mrs r3, msp                        \n"
		"   str r3, [r0, #4]                   \n"
		"   mrs r3, psp                        \n"
		"   str r3, [r0, #8]                   \n"

		/* SCB fault 状态寄存器 */
		"   ldr r2, =0xE000ED28                \n"
		"   ldr r3, [r2, #0]                   \n"
		"   str r3, [r0, #52]                  \n"  /* cfsr */
		"   ldr r3, [r2, #4]                   \n"
		"   str r3, [r0, #56]                  \n"  /* hfsr */
		"   ldr r3, [r2, #12]                  \n"
		"   str r3, [r0, #60]                  \n"  /* mmfar */
		"   ldr r3, [r2, #16]                  \n"
		"   str r3, [r0, #64]                  \n"  /* bfar */

		"   ldr r3, =0xDEADBEEF                \n"
		"   str r3, [r0, #0]                   \n"  /* magic 最后写 */
		"   dsb                                \n"
		"   isb                                \n"
		"1: b 1b                               \n"
	);
}
