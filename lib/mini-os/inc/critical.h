/**
 * @file critical.h
 * @author H-000-H
 * @brief Critical-section macros (included via redef.h after mini_os_irq_* declarations).
 * @copyright SPDX-License-Identifier: Apache-2.0
 */
#ifndef CRITICAL_H
#define CRITICAL_H

/** Non-nestable critical section: unconditionally masks/unmasks interrupts. */
#define MINI_OS_ENTER_CRITICAL() mini_os_irq_disable()
#define MINI_OS_EXIT_CRITICAL() mini_os_irq_enable()

/** Nestable critical section: saves and restores prior interrupt state. */
#define MINI_OS_ENTER_CRITICAL_STRICT() mini_os_irq_save()
#define MINI_OS_EXIT_CRITICAL_STRICT(irq_level) mini_os_irq_restore(irq_level)

#endif /* CRITICAL_H */
