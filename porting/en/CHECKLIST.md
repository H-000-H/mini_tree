# mini-tree Chip Porting Checklist

> Check off `[x]` directly in your editor or in the offline HTML docs portal to track porting progress; every item lists its template/source path and key contracts.

---

## 1. Project Integration & Device Tree (`DTS` / `Kconfig`)

- [ ] **Create board injection script** `[Required]` — `<proj>/board/board_port.cmake`
  - Only `mini_tree_register(DTS ...)` is required; `board/dtsi` and `board/dt-bindings` are inferred automatically from the DTS directory. Append `mini_tree_register(LIB ...)` as needed for OS or third-party libraries.
- [ ] **Configure Kconfig** `[Required]` — `<proj>/board/config/*.config`
  - Select `CONFIG_PLATFORM_*` (`ARM_CMx` / `RISCV` / `ESP32`) and `CONFIG_OS_*`, passed via `-DKCONFIG_DOT`.
- [ ] **Write Board DTS & SoC DTSI** `[Required]` — `../../board/dtsi/example-soc.dtsi` → `<proj>/board/dts/board.dts`
  - Configure `/cpus/cpu@0 clock-frequency` and `/chosen { tick-rate; scheduler-tim; }`, and enable needed peripherals with `status = "okay"`.
  - If `/cpus/cpu@0` is declared, a real clock frequency is mandatory (otherwise `dt_config_gen.h` triggers `#error`); omitting `cpus` entirely falls back to 16 MHz, causing inaccurate SysTick timing.
  - **NEVER put `.dtsi` inside `-I` / `VENDOR_INC_DIRS`**: `dtc-lite` treats `-I` headers as vendor macro-only headers and silently drops all device nodes (`DEV_ID_COUNT == 1` with 0 errors). Inline SoC nodes directly into `board.dts` or include them via `/include/` from a non-`-I` directory; keep `-I` strictly for pure C macro headers.
  - **Fail-fast hardening**: Assert `DEV_ID_COUNT > 1` right after generation and abort with `FATAL_ERROR` if equal to 1 (see [PORTING_GUIDE.md Topic A.1](PORTING_GUIDE.md#topic-a-three-silent-pitfalls-fail-fast-hardening--debugging)).
- [ ] **Build HAL strong symbols as an `OBJECT` library (no `error_symbols.ld` needed)** `[Required]` — `<proj>/hal/CMakeLists.txt` | Template: [../template/hal/CMakeLists.txt](../template/hal/CMakeLists.txt)
  - Must use `add_library(... OBJECT ...)` to override `MINI_WEAK` stubs in `libmini_tree.a`; `ERR_BASE` is built into `status.h`, so no extra linker script is required.
  - Using a `STATIC` library compiles cleanly but weak stubs win at link time, resulting in "hardware does nothing" — see [PORTING_GUIDE.md Topic A.2](PORTING_GUIDE.md#topic-a-three-silent-pitfalls-fail-fast-hardening--debugging).
  - The glob only collects `hal_*.c`: delete unused peripheral files; `arch_tick_port.c` is excluded by default so it does not clobber default SysTick.
  - **Fail-fast hardening**: After linking, verify via `nm`/`.map` that board `hal_*` symbols resolve to strong `T`/`t` definitions rather than `MINI_WEAK` stubs (`W`).
- [ ] **Simplify `open`/`close` on resident custom drivers** `[Optional]` — `../../board/include/device.h` (`file_operations`)
  - Resident drivers fully initialized in `probe()` may leave `open`/`init`/`close` as `NULL` and transition directly to `RUNNING` after `probe`.

---

## 2. Architecture Primitives & Tick Source (`arch` / `tick`)

- [ ] **Verify architecture assembly layer** `[Required]` — `../../arch/arm/cortex-m/arch_asm.S` | `../../arch/riscv/arch_asm.S` | `../../arch/esp/arch_esp.c`
  - Selected automatically by Kconfig; provides `arch_irq_save/restore/disable/enable`, `arch_in_isr`, `arch_wfi`, `arch_nop`, and `arch_dmb/dsb/isb`.
- [ ] **Configure scheduler tick source** `[Required]` — Template: [../template/hal/arch_tick_port.c](../template/hal/arch_tick_port.c)
  - ARM uses SysTick by default; RISC-V configures `chosen { scheduler-tim }` in DTS, or strongly overrides `arch_tick_init/deinit` and calls `arch_tick_irq_handler()` in the tick ISR.
  - When using `arch_tick_port.c`, add it explicitly to `board_hal` sources (not matched by `hal_*.c` glob).
- [ ] **Explicitly configure CPU clock in startup code to match DTS** `[Required]` — Template: [../template/User/main.c](../template/User/main.c)
  - Vendor startup templates often stay at power-on default clock (e.g., CubeF1 `SystemInit()` defaults to HSI 8 MHz); without switching to target clock (HSE×9 → 72 MHz), all baud rates and timers scale incorrectly ("runs but garbled output").
  - Ensure actual startup clock == DTS `/cpus/cpu@0 clock-frequency` (`DTC_GEN_CPU_CLOCK_HZ`); **fail-fast hardening**: add a boot-time assertion that halts immediately on mismatch (see [PORTING_GUIDE.md §9](PORTING_GUIDE.md#9-usermainc--main-entry--clock)).
- [ ] **Wire system exceptions & main entry** `[Required]` — Templates: [../template/User/main.c](../template/User/main.c) · [../template/User/it_template.c](../template/User/it_template.c)
  - Board code only provides `NMI_Handler` / `HardFault_Handler` (`enter_safe_state()` requires a string `reason` parameter).
  - Do **NOT** define `SysTick_Handler`: bare-metal provides a weak one in `arch_tick.c` and RT-Thread provides a strong one in `mini_backend_rtthread.c`; defining another strong symbol causes duplicate definition errors.
  - In `main()`, use `mini_tree_init()` + `mini_tree_start_with_schedule()` (framework manages scheduling per backend); for a custom main loop, use `mini_tree_init()` + `mini_tree_start()` + `mini_tree_system_loop()`.

---

## 3. System Safety & Interrupts (`hal/amp` / `hal/system`)

- [ ] **Implement IRQ control & core query (`hal_amp.c`)** `[Required]` — Template: [../../hal/amp/hal_amp.c](../../hal/amp/hal_amp.c)
  - Implement `hal_cpu_emergency_stop_all_cores` and `hal_cpu_get_id`; non-Cortex-M targets (e.g., RISC-V) must also strongly override `hal_irq_enable/disable/set_priority/get_priority` and `hal_is_in_isr`.
- [ ] **Implement safe-state callbacks (`hal_platform_safety.c`)** `[Required]` — Template: [../../hal/system/hal_platform_safety.c](../../hal/system/hal_platform_safety.c)
  - Implement `hal_platform_critical_hardware_lock`, `hal_pwm_force_stop_all`, and `hal_platform_nmi_emergency_stamp`.

---

## 4. Basic IO, Timer & Watchdog HAL (`hal/*`)

- [ ] **GPIO (`hal_gpio.c`)** `[Optional]` — Template: [../../hal/gpio/hal_gpio.c](../../hal/gpio/hal_gpio.c)
  - `init` configures mode/pull/initial level; `deinit` restores floating input or analog state; do not hijack application EXTI vectors.
- [ ] **Timer (`hal_tim.c`)** `[Optional]` — Template: [../../hal/tim/hal_tim.c](../../hal/tim/hal_tim.c)
  - `init` configures hardware without starting it; `start`/`stop` control enable; align PWM duty cycle and polarity with `hal_tim.h`.
- [ ] **Independent Watchdog (`hal_iwdg.c`)** `[Optional]` — Template: [../../hal/iwdg/hal_iwdg.c](../../hal/iwdg/hal_iwdg.c)
  - `init` caches config without starting; `start` runs only on first `open`; `set_long_timeout` preserves normal timeout for `restore`.
- [ ] **Window Watchdog (`hal_wwdg.c`)** `[Optional]` — Template: [../../hal/wwdg/hal_wwdg.c](../../hal/wwdg/hal_wwdg.c)
  - Feed only within the valid window; do not silently swallow the Early Wakeup Interrupt (EWI) flag.
- [ ] **Real-Time Clock (`hal_rtc.c`)** `[Optional]` — Template: [../../hal/rtc/hal_rtc.c](../../hal/rtc/hal_rtc.c)
  - `init`/`open` preserve existing backup-domain timekeeping; `close` does not stop main counting; `set_alarm` must allow `cb == NULL`.

---

## 5. Communication Bus HAL (`hal/*`)

> Protocol buses are managed uniformly by `board/src/bus.c` for lifecycle and O(1) client handles (no `bus_controller_ops` vtable or `strcmp`).

- [ ] **UART (`hal_uart.c`)** `[Optional]` — Template: [../../hal/uart/hal_uart.c](../../hal/uart/hal_uart.c)
  - Keep `dev_init` and `hw_open` separate; do not cache transient stack pointers in `read`/`write`; return `MINI_ERR_NOTSUPP` if DMA is unimplemented.
- [ ] **SPI (`hal_spi.c`)** `[Optional]` — Template: [../../hal/spi/hal_spi.c](../../hal/spi/hal_spi.c)
  - Support TX-only and RX-only transfers; keep CS high in `dev_hw_close`; re-opening after runtime `cfg` change must apply new settings while preserving Master mode.
- [ ] **I2C (`hal_i2c.c`)** `[Optional]` — Template: [../../hal/i2c/hal_i2c.c](../../hal/i2c/hal_i2c.c)
  - Gate hardware & clocks in `hw_open`/`close`; validate address and timeout on transfers; do not swallow bus error codes.
- [ ] **CAN (`hal_can.c`)** `[Optional]` — Template: [../../hal/can/hal_can.c](../../hal/can/hal_can.c)
  - Nest `hw_open`/`close` strictly by shared refcount; return `MINI_ERR_AGAIN` on empty FIFO when `timeout == 0`; isolate message RAM across multiple nodes.
- [ ] **I2S (`hal_i2s.c`)** `[Optional]` — Template: [../../hal/i2s/hal_i2s.c](../../hal/i2s/hal_i2s.c)
  - Async transfer callbacks must deliver completion notification; never drop the async handle.
- [ ] **USB (`hal_usb.c` + TinyUSB port)** `[Optional]` — Template: [../../hal/usb/hal_usb.c](../../hal/usb/hal_usb.c)
  - `bus_host_init` must not prematurely enable interrupts or take over TinyUSB state machine; IRQ gating is controlled by `hal_usb_irq_enable`/`disable`.

---

## 6. Analog, On-Chip Flash, Ethernet & Compute HAL

- [ ] **ADC (`hal_adc.c`)** `[Optional]` — Template: [../../hal/adc/hal_adc.c](../../hal/adc/hal_adc.c)
  - `init` must not start conversion prematurely; `deinit_all_adcx` must not clear the host pointer; `deinit_adcx_channel` updates scan length accordingly.
- [ ] **DAC (`hal_dac.c`)** `[Optional]` — Template: [../../hal/dac/hal_dac.c](../../hal/dac/hal_dac.c)
  - `set_value` writes raw hardware DAC code directly (`vfs-dac` handles scaling/calibration); `force_stop` halts output immediately without clearing the host pointer.
- [ ] **OPA Programmable Op-Amp (`hal_opa.c`)** `[Optional]` — Template: [../../hal/opa/hal_opa.c](../../hal/opa/hal_opa.c)
  - `init` configures analog pins, input mux, and gain without enabling output prematurely; `vfs-opa` auto-enables and enters `RUNNING` after `probe`.
- [ ] **On-Chip Flash (`hal_flash.c`)** `[Optional]` — Template: [../../hal/flash/hal_flash.c](../../hal/flash/hal_flash.c)
  - `write` must never silently erase a full page; `erase`/`write` must check alignment and bounds and re-lock Flash afterward. One port serves `vfs-flash`, `mini-log`, and `mini-ota`.
- [ ] **Bind `mini-log` / `mini-ota` Flash slots** `[Optional]` — API: [../../system/include/flash_bridge.h](../../system/include/flash_bridge.h)
  - Call `mini_log_flash_bind_dev()` and `mini_ota_flash_bind_devs()`, forwarding through `vfs-flash` `FLASH_CMD_*` ioctls.
- [ ] **On-Chip Ethernet (`hal_eth.c`)** `[Optional]` — Template: [../../hal/eth/hal_eth.c](../../hal/eth/hal_eth.c)
  - `hal_eth` handles only L2 raw frame TX/RX and MDIO link queries (zero lwIP dependency); when lwIP is enabled, mount `net/port/ethif` via `ethif_init_dev()`.
- [ ] **Hardware TRNG (`hal_rng.c`, HAL-Only)** `[Optional]` — Template: [../../hal/rng/hal_rng.c](../../hal/rng/hal_rng.c)
  - Bypasses VFS; fills byte buffer under internal lock; automatically preferred by `mbedtls_hardware_poll` in `tls_client.c`.
- [ ] **Hardware CRC (`hal_crc.c`, HAL-Only)** `[Optional]` — Template: [../../hal/crc/hal_crc.c](../../hal/crc/hal_crc.c)
  - Bypasses VFS; protect shared hardware registers with a mutex; return `MINI_ERR_NOTSUPP` if 16-bit hardware mode is unsupported.

---

## 7. Build & Contract Verification (Fail-Fast Checks for 3 Silent Pitfalls)

- [ ] **Full build & strong-symbol override check** `[Required]` — `cmake --build build/Debug`
  - Confirm 0 errors / 0 warnings, and verify in `.map` / `nm` that board `hal_*` strong symbols override `libmini_tree.a` weak stubs.
- [ ] **Pitfall A check: Device Tree nodes actually generated** `[Required]` — Open `<build>/generated/board/mini_tree/board_nodes.h`
  - `DEV_ID_COUNT > 1` and target `DEV_ID_*` enums exist; if equal to 1, `.dtsi` was dropped by `-I` — check include paths first.
- [ ] **Pitfall B check: Strong implementations actually linked** `[Required]` — `arm-none-eabi-nm -C build/Debug/xxx.elf | grep hal_uart_init`
  - Must show board `.o` (`T`/`t`), not `libmini_tree.a` (`W`); if only `W` appears, HAL was built as `STATIC` — switch to `OBJECT`.
- [ ] **Pitfall C check: CPU clock assumption established** `[Required]` — UART loopback / tick period measurement
  - Actual baud rate matches config and startup clock == `DTC_GEN_CPU_CLOCK_HZ`. If output is garbled or timing is off by a fixed ratio, check the clock tree before debugging app logic.
  - Full root causes, fail-fast snippets, and debug order: [PORTING_GUIDE.md Topic A](PORTING_GUIDE.md#topic-a-three-silent-pitfalls-fail-fast-hardening--debugging).
