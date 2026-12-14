/**
 * @file arch_asm.S
 * @author H-000-H
 * @brief ARM Cortex-M 架构汇编原语 (M0/M0+/M3/M4/M7/M33)
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

	.syntax unified
	.thumb

	.section .text.arch_irq_save, "ax", %progbits
	.global arch_irq_save
	.type arch_irq_save, %function
	.thumb_func
arch_irq_save:
	mrs	r0, primask
	cpsid	i
	bx	lr
	.size arch_irq_save, . - arch_irq_save

	.section .text.arch_irq_restore, "ax", %progbits
	.global arch_irq_restore
	.type arch_irq_restore, %function
	.thumb_func
arch_irq_restore:
	msr	primask, r0
	bx	lr
	.size arch_irq_restore, . - arch_irq_restore

	.section .text.arch_irq_disable, "ax", %progbits
	.global arch_irq_disable
	.type arch_irq_disable, %function
	.thumb_func
arch_irq_disable:
	cpsid	i
	bx	lr
	.size arch_irq_disable, . - arch_irq_disable

	.section .text.arch_irq_enable, "ax", %progbits
	.global arch_irq_enable
	.type arch_irq_enable, %function
	.thumb_func
arch_irq_enable:
	cpsie	i
	bx	lr
	.size arch_irq_enable, . - arch_irq_enable

	.section .text.arch_in_isr, "ax", %progbits
	.global arch_in_isr
	.type arch_in_isr, %function
	.thumb_func
arch_in_isr:
	mrs	r0, ipsr
	bx	lr
	.size arch_in_isr, . - arch_in_isr

	.section .text.arch_wfi, "ax", %progbits
	.global arch_wfi
	.type arch_wfi, %function
	.thumb_func
arch_wfi:
	wfi
	bx	lr
	.size arch_wfi, . - arch_wfi

	.section .text.arch_nop, "ax", %progbits
	.global arch_nop
	.type arch_nop, %function
	.thumb_func
arch_nop:
	nop
	bx	lr
	.size arch_nop, . - arch_nop

	.section .text.arch_dmb, "ax", %progbits
	.global arch_dmb
	.type arch_dmb, %function
	.thumb_func
arch_dmb:
	dmb
	bx	lr
	.size arch_dmb, . - arch_dmb

	.section .text.arch_dsb, "ax", %progbits
	.global arch_dsb
	.type arch_dsb, %function
	.thumb_func
arch_dsb:
	dsb
	bx	lr
	.size arch_dsb, . - arch_dsb

	.section .text.arch_isb, "ax", %progbits
	.global arch_isb
	.type arch_isb, %function
	.thumb_func
arch_isb:
	isb
	bx	lr
	.size arch_isb, . - arch_isb
