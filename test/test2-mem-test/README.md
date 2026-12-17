# test2-mem-test (STM32F103C8T6 Flash / RAM & Multi-Coroutine Business App)

C++ `app`-style STM32F103C8T6 (`64 KB Flash / 20 KB RAM`) real-world multi-coroutine application using `porting/examples/stm32f103/hal/` (ST LL drivers + `stm32f1xx_ll_*.h` DTS macros) and bare-metal `xtask` (`PT_BEGIN` / `PT_DELAY` / `PT_SEM_WAIT` / `x_sem_t` / `bh_work_queue`).

## Application Architecture (`app/`)

- [`app/main.cc`](app/main.cc): `mini_tree_init()` -> `app::register_thread()` -> `mini_tree_start_with_schedule()`
- [`app/thread/app-thread.*`](app/thread/app-thread.cc): Initializes binary semaphores (`sem_telemetry`, `sem_log`), starts `bh_work_queue`, and registers 4 cooperative tasks:
  - `LedThread` ([`app/led/thread/led-thread.cc`](app/led/thread/led-thread.cc)): Heartbeat LED (`led0`) + watchdog feed (`iwdg0`) every `500 ms` via `PT_DELAY`.
  - `SensorThread` ([`app/sensor/thread/sensor-thread.cc`](app/sensor/thread/sensor-thread.cc)): Submits startup EEPROM boot-count persistence & NOR JEDEC read via `bh_work_queue`, samples `sht30` (`env0`) + `mpu6050` (`imu0`) every `1000 ms`, and signals `sem_telemetry`.
  - `DisplayThread` ([`app/display/thread/display-thread.cc`](app/display/thread/display-thread.cc)): Blocks on `PT_SEM_WAIT(&sem_telemetry)`, evaluates temperature alarm threshold (`>= 28.00 °C`) to drive `relay0`, renders level bar on `ssd1306` (`oled0`), and signals `sem_log`.
  - `ConsoleThread` ([`app/uart/thread/console-thread.cc`](app/uart/thread/console-thread.cc)): Blocks on `PT_SEM_WAIT(&sem_log)` and formats telemetry lines over UART (`console`).

## Prerequisites

Place ST CubeMX `Drivers/` (`CMSIS` + `STM32F1xx_HAL_Driver`) and `Core/` (`Inc/stm32f1xx_hal_conf.h`, `Src/system_stm32f1xx.c`) in this directory before configuring:

```bash
cmake -S . -B build_os -G Ninja -DCMAKE_BUILD_TYPE=MinSizeRel
cmake --build build_os
```

> [!NOTE]
> `board.dts` enables `iwdg0` (`status = "okay"`) and 22 DTS nodes (including 6 peripheral drivers) for full Flash/RAM ceiling measurement. For Renode simulation (`renode/run.sh`), set `iwdg0` to `status = "disabled"` because Renode `stm32f103.repl` does not emulate `RCC:CSR LSIRDY` polling in `hal_iwdg.c`.

## Measured Total Footprint (`MinSizeRel`, `-Os`)

- **4 cooperative C++ business tasks + 22 active DTS nodes (`iwdg0` okay + 6 drivers: `w25qxx`, `at24c02`, `relay`, `mpu6050`, `sht30`, `ssd1306`) + `BH` + `xtask` (`PT_*` / `x_sem_t`) + `mini-log`**:
  - `FLASH`: **59,960 B / 65,536 B (91.49%)** — 5,576 B remaining
  - `RAM`: **11,048 B / 20,480 B (53.95%)** — 9,432 B remaining (includes `4,100 B` `._user_heap_stack`)
- **RAM-exhaustion & full-load reports**: see [`docs/cn/memory_footprint.md`](../../docs/cn/memory_footprint.md#9-stm32f103c8t6testtest2-mem-test多配置与满额压测) (`FLASH: 60,668 B`, `RAM: 20,344 B`).

## Architecture Layer Footprint Breakdown (`59,960 B` Flash / `11,048 B` RAM)

Parsed from `build_os/f103_app_test.map` (exact match to `arm-none-eabi-size -A`):

| Layer / Module | Flash (B) | Flash % of Used | RAM (B) | RAM % of Used | Notes |
| --- | ---: | ---: | ---: | ---: | --- |
| `vfs/` (`gpio/uart/spi/i2c/tim/iwdg`) | 11,752 | 19.60% | 1,016 | 9.20% | VFS dispatch & device ops |
| `board/` (`device/driver/bus/lifecycle`) | 4,458 | 7.43% | 1,188 | 10.75% | Device registry, lifecycle, bus core |
| `dts-gen` (`board_probe/devtable`) | 2,735 | 4.56% | 0 | 0.00% | Generated tables for 22 DTS nodes |
| `bus/` (`spi/i2c/uart`) | 2,542 | 4.24% | 2,105 | 19.05% | Bus framing, locking, transfer buffers |
| `mini-log/` | 1,530 | 2.55% | 540 | 4.89% | Ring buffer + log formatter |
| `xtask/` (`coop/sem`) | 1,202 | 2.00% | 160 | 1.45% | Cooperative scheduler, time wheel & `x_sem_t` |
| `bh/` (`work_queue`) | 928 | 1.55% | 112 | 1.01% | 4-priority bottom-half work queue |
| `core/` (`bare/time/slot`) | 484 | 0.81% | 0 | 0.00% | Bare backend, tick, slot helpers |
| `algorithm/` (`buffer`) | 382 | 0.64% | 0 | 0.00% | Ring/double buffer primitives |
| `system/` (`init/safe_state/flash_bridge`) | 290 | 0.48% | 2 | 0.02% | `mini_tree_init()`, `mini_tree_start_with_schedule()` |
| `arch/` (`cortex-m`) | 76 | 0.13% | 0 | 0.00% | `arch_asm.S`, `arch_tick.c` |
| `hal/` (core hal) | 6 | 0.01% | 0 | 0.00% | Core HAL glue |
| **Subtotal: mini-tree Architecture** | **26,385** | **44.00%** | **5,123** | **46.37%** | **40.26% of 64 KB Flash / 25.01% of 20 KB RAM** |
| `drivers/` (6 device drivers) | 4,632 | 7.73% | 302 | 2.73% | `ssd1306`, `at24c02`, `sht30`, `mpu6050`, `relay`, `w25qxx` |
| `board_hal/` (ST LL adapters) | 12,383 | 20.65% | 96 | 0.87% | `hal_i2c`, `hal_spi` (+96 B RAM), `hal_tim`, `hal_uart`, `hal_gpio`, `hal_iwdg`, `hal_amp` |
| `stm32f1_periph/` (ST CMSIS + LL) | 2,201 | 3.67% | 0 | 0.00% | `system_stm32f1xx.c` + ST LL functions |
| `app/` + `startup_it.c` | 10,576 | 17.64% | 516 | 4.67% | Vector table (`304 B`) + 4 C++ service classes & coroutine threads |
| `toolchain` (`newlib-nano/libgcc`) | 3,694 | 6.16% | 847 | 7.67% | C/C++ runtime & `snprintf` (`libc_nano`) |
| `._user_heap_stack` + `*fill*` | 89 | 0.15% | 4,164 | 37.69% | `4,100 B` heap/stack + `64 B` RAM / `89 B` Flash alignment |
| **Total** | **59,960** | **100.00%** | **11,048** | **100.00%** | **91.49% of 64 KB Flash / 53.95% of 20 KB RAM** |
