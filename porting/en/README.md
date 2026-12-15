# mini-tree Board Porting Entry (`porting/`)

> **File-by-File Porting Guide (Recommended Entry)**: See [PORTING_GUIDE.md](PORTING_GUIDE.md) — organized by "how to port each file". Copy `../template/` to your new project root and follow it step by step; includes fail-fast hardening for the three silent pitfalls (`-I`/`.dtsi`, `OBJECT` library, CPU clock).
> **Offline Documentation Portal**: [../../docs/index.html](../../docs/index.html) (see root [../../README.md](../../README.md) for usage and regeneration).
> **Porting Checklist**: See [CHECKLIST.md](CHECKLIST.md) (categorized `[x]` checklist to track progress).
> **Ready-to-Use Porting Template**: Copy [../template/](../template/) to your project root (contains `board/` plus strong-symbol `hal_*.c` templates without `MINI_WEAK` and `CMakeLists.txt`); delete unused peripheral files as needed.
> **Device Tree Internals & Details**: See [../../docs/en/device_tree_porting.md](../../docs/en/device_tree_porting.md).

When integrating `mini-tree` into an external project, all entry files to modify or copy are indexed into 4 categories below:

---

## 1. Project Integration & Device Tree (Required)

| Porting Item | External Project Path | Notes / Template Reference |
| :--- | :--- | :--- |
| Root Build Script | `<proj>/CMakeLists.txt` | Reference [../template/CMakeLists.txt](../template/CMakeLists.txt) (inject `MINI_TREE_BOARD_PORT` / `KCONFIG_DOT` and link `board_hal`) |
| Board Injection Script | `<proj>/board/board_port.cmake` | Reference [../template/board/board_port.cmake](../template/board/board_port.cmake) |
| Kconfig Configuration | `<proj>/board/config/bare.config` | Reference [../template/board/config/bare.config](../template/board/config/bare.config) |
| Board DTS | `<proj>/board/dts/board.dts` | Reference [../template/board/dts/board.dts](../template/board/dts/board.dts) |
| SoC DTSI | `<proj>/board/dtsi/<soc>.dtsi` | Reference [../template/board/dtsi/example-soc.dtsi](../template/board/dtsi/example-soc.dtsi); additional VFS/peripheral snippets in `../../board/dtsi/` |
| Main Entry & Exceptions | `<proj>/User/main.c`, `*_it.c` | Reference [../template/User/main.c](../template/User/main.c) and [../template/User/it_template.c](../template/User/it_template.c) (`NMI` / `HardFault`; do **NOT** define `SysTick_Handler` — provided by the framework) |
| Custom Tick Override | `<proj>/hal/arch_tick_port.c` | Reference [../template/hal/arch_tick_port.c](../template/hal/arch_tick_port.c) (optional on RISC-V when not using `chosen TIM`; excluded from `board_hal` glob by default, add manually if needed) |

---

## 2. Architecture Primitives & Tick Source (By CPU Architecture)

| Architecture | Built-in `mini-tree` Implementation | What the External Project Needs |
| :--- | :--- | :--- |
| ARM Cortex-M | [../../arch/arm/cortex-m/arch_asm.S](../../arch/arm/cortex-m/arch_asm.S) + [arch_tick.c](../../arch/arm/cortex-m/arch_tick.c) | Ready out of the box; to replace SysTick with a hardware TIM, set `chosen { scheduler-tim }` in DTS or strongly override `arch_tick_init` |
| RISC-V | [../../arch/riscv/arch_asm.S](../../arch/riscv/arch_asm.S) + [arch_tick_stub.c](../../arch/stub/arch_tick_stub.c) | Configure `chosen { scheduler-tim }` in DTS, or strongly override `arch_tick_init/deinit` and call `arch_tick_irq_handler()` in the tick ISR |
| ESP-IDF | [../../arch/esp/arch_esp.c](../../arch/esp/arch_esp.c) + [arch_tick_stub.c](../../arch/stub/arch_tick_stub.c) | Automatically uses FreeRTOS / IDF abstraction; no manual porting needed |

---

## 3. System Safety & Multi-Core Interrupts (`hal/amp/`, `hal/system/`)

> External projects MUST compile strong-symbol HAL implementations into an **`OBJECT` library** or **directly into the executable target** so they override the `MINI_WEAK` stubs in `libmini_tree.a`.

| Template File | Required / Key Symbols |
| :--- | :--- |
| [../../hal/amp/hal_amp.c](../../hal/amp/hal_amp.c) | `hal_cpu_emergency_stop_all_cores`, `hal_cpu_get_id`; non-Cortex-M targets (e.g., RISC-V) must also override `hal_irq_enable/disable/set_priority/get_priority` and `hal_is_in_isr` |
| [../../hal/system/hal_platform_safety.c](../../hal/system/hal_platform_safety.c) | Safe-state shutdown: `hal_platform_critical_hardware_lock`, `hal_pwm_force_stop_all`, `hal_platform_nmi_emergency_stamp` |

---

## 4. Peripheral HAL Strong Overrides (Copy Only Used Peripherals)

Every function in each `.c` file is annotated with `@note` platform contracts (**Do / Do Not**):

- **Basic IO / Timer / Watchdog / RTC**:
  - [../../hal/gpio/hal_gpio.c](../../hal/gpio/hal_gpio.c)
  - [../../hal/tim/hal_tim.c](../../hal/tim/hal_tim.c)
  - [../../hal/iwdg/hal_iwdg.c](../../hal/iwdg/hal_iwdg.c)
  - [../../hal/wwdg/hal_wwdg.c](../../hal/wwdg/hal_wwdg.c)
  - [../../hal/rtc/hal_rtc.c](../../hal/rtc/hal_rtc.c)
- **Communication Buses**:
  - [../../hal/uart/hal_uart.c](../../hal/uart/hal_uart.c)
  - [../../hal/spi/hal_spi.c](../../hal/spi/hal_spi.c)
  - [../../hal/i2c/hal_i2c.c](../../hal/i2c/hal_i2c.c)
  - [../../hal/can/hal_can.c](../../hal/can/hal_can.c)
  - [../../hal/i2s/hal_i2s.c](../../hal/i2s/hal_i2s.c)
  - [../../hal/usb/hal_usb.c](../../hal/usb/hal_usb.c)
- **Analog Peripherals**:
  - [../../hal/adc/hal_adc.c](../../hal/adc/hal_adc.c)
  - [../../hal/dac/hal_dac.c](../../hal/dac/hal_dac.c)
  - [../../hal/opa/hal_opa.c](../../hal/opa/hal_opa.c)
- **On-Chip Storage, Networking & Crypto/Compute (HAL-Only)**:
  - [../../hal/flash/hal_flash.c](../../hal/flash/hal_flash.c) (one port serves `vfs-flash`, `mini-log`, and `mini-ota`)
  - [../../hal/eth/hal_eth.c](../../hal/eth/hal_eth.c) (on-chip Ethernet MAC/PHY; lwIP integrates via `net/port/ethif`)
  - [../../hal/rng/hal_rng.c](../../hal/rng/hal_rng.c) (HAL-Only TRNG; automatically preferred by TLS)
  - [../../hal/crc/hal_crc.c](../../hal/crc/hal_crc.c) (HAL-Only hardware CRC with internal mutex protection)
