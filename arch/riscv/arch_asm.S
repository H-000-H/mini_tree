/**
 * @file arch_asm.S
 * @author H-000-H
 * @brief RISC-V 架构汇编原语 (RV32 / RV64, Machine Mode mstatus.MIE)
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

	.section .text.arch_irq_save, "ax", @progbits
	.global arch_irq_save
	.type arch_irq_save, @function
arch_irq_save:
	csrrci	a0, mstatus, 8
	ret
	.size arch_irq_save, . - arch_irq_save

	.section .text.arch_irq_restore, "ax", @progbits
	.global arch_irq_restore
	.type arch_irq_restore, @function
arch_irq_restore:
	andi	a0, a0, 8
	beqz	a0, 1f
	csrsi	mstatus, 8
1:
	ret
	.size arch_irq_restore, . - arch_irq_restore

	.section .text.arch_irq_disable, "ax", @progbits
	.global arch_irq_disable
	.type arch_irq_disable, @function
arch_irq_disable:
	csrci	mstatus, 8
	ret
	.size arch_irq_disable, . - arch_irq_disable

	.section .text.arch_irq_enable, "ax", @progbits
	.global arch_irq_enable
	.type arch_irq_enable, @function
arch_irq_enable:
	csrsi	mstatus, 8
	ret
	.size arch_irq_enable, . - arch_irq_enable

	.section .text.arch_in_isr, "ax", @progbits
	.global arch_in_isr
	.type arch_in_isr, @function
arch_in_isr:
	csrr	a0, mcause
	ret
	.size arch_in_isr, . - arch_in_isr

	.section .text.arch_wfi, "ax", @progbits
	.global arch_wfi
	.type arch_wfi, @function
arch_wfi:
	wfi
	ret
	.size arch_wfi, . - arch_wfi

	.section .text.arch_nop, "ax", @progbits
	.global arch_nop
	.type arch_nop, @function
arch_nop:
	nop
	ret
	.size arch_nop, . - arch_nop

	.section .text.arch_dmb, "ax", @progbits
	.global arch_dmb
	.type arch_dmb, @function
arch_dmb:
	fence	iorw, iorw
	ret
	.size arch_dmb, . - arch_dmb

	.section .text.arch_dsb, "ax", @progbits
	.global arch_dsb
	.type arch_dsb, @function
arch_dsb:
	fence	iorw, iorw
	ret
	.size arch_dsb, . - arch_dsb

	.section .text.arch_isb, "ax", @progbits
	.global arch_isb
	.type arch_isb, @function
arch_isb:
	fence.i
	ret
	.size arch_isb, . - arch_isb
