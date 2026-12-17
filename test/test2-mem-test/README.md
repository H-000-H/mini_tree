# test2-mem-test (STM32F103C8T6 Flash / RAM & Architecture Footprint Analysis)

C++ `app`-style STM32F103C8T6 (`64 KB Flash / 20 KB RAM`) memory & peripheral test using `porting/examples/stm32f103/hal/` (ST LL drivers + `stm32f1xx_ll_*.h` DTS macros).

## Prerequisites

Place ST CubeMX `Drivers/` (`CMSIS` + `STM32F1xx_HAL_Driver`) and `Core/` (`Inc/stm32f1xx_hal_conf.h`, `Src/system_stm32f1xx.c`) in this directory before configuring:

```bash
cmake -S . -B build_os -G Ninja -DCMAKE_BUILD_TYPE=MinSizeRel
cmake --build build_os
```

> [!NOTE]
> `board.dts` enables `iwdg0` (`status = "okay"`) and 22 DTS nodes (including 6 peripheral drivers) for full Flash/RAM ceiling measurement. For Renode simulation (`renode/run.sh`), set `iwdg0` to `status = "disabled"` because Renode `stm32f103.repl` does not emulate `RCC:CSR LSIRDY` polling in `hal_iwdg.c`.

## Measured Total Footprint (`MinSizeRel`, `-Os`)

- **22 active DTS nodes (`iwdg0` okay + 6 drivers: `w25qxx`, `at24c02`, `relay`, `mpu6050`, `sht30`, `ssd1306`) + `BH` + `xtask` + `mini-log`**:
  - `FLASH`: **56,192 B / 65,536 B (85.74%)** — 9,344 B remaining
  - `RAM`: **10,648 B / 20,480 B (51.99%)** — 9,832 B remaining (includes `4,100 B` `._user_heap_stack`)
- **Baseline Renode-passing config (15 active DTS nodes, `iwdg0` disabled, 3 drivers)**:
  - `FLASH`: `50,404 B / 64 KB (76.91%)`, `RAM`: `9,624 B / 20 KB (46.99%)`
  - Renode output: `![F103_APP] init done* u=1 l=1/1 s=1/1 t=1 b=1 e=1 n=1 r=1 m=1 w=1 rx=AA 55 12 34 [F103_APP] PASS`

## Architecture Layer Footprint Breakdown (`56,192 B` Flash / `10,648 B` RAM)

Parsed from `build_os/f103_app_test.map` (exact match to `arm-none-eabi-size -A`):

| Layer / Module | Flash (B) | Flash % of Used | RAM (B) | RAM % of Used | Notes |
| --- | ---: | ---: | ---: | ---: | --- |
| `vfs/` (`gpio/uart/spi/i2c/tim/iwdg`) | 11,752 | 20.91% | 1,016 | 9.54% | VFS dispatch & device ops |
| `board/` (`device/driver/bus/lifecycle`) | 4,458 | 7.93% | 1,188 | 11.16% | Device registry, lifecycle, bus core |
| `dts-gen` (`board_probe/devtable`) | 2,735 | 4.87% | 0 | 0.00% | Generated tables for 22 DTS nodes |
| `bus/` (`spi/i2c/uart`) | 2,542 | 4.52% | 2,105 | 19.77% | Bus framing, locking, transfer buffers |
| `mini-log/` | 1,530 | 2.72% | 540 | 5.07% | Ring buffer + log formatter |
| `bh/` (`work_queue`) | 932 | 1.66% | 112 | 1.05% | 4-priority bottom-half work queue |
| `xtask/` (`coop/sem`) | 818 | 1.46% | 156 | 1.47% | Cooperative scheduler & semaphores |
| `core/` (`bare/time/slot`) | 484 | 0.86% | 0 | 0.00% | Bare backend, tick, slot helpers |
| `algorithm/` (`buffer`) | 382 | 0.68% | 0 | 0.00% | Ring/double buffer primitives |
| `system/` (`init/safe_state/flash_bridge`) | 222 | 0.40% | 1 | 0.01% | `mini_tree_init()` orchestration |
| `arch/` (`cortex-m`) | 72 | 0.13% | 0 | 0.00% | `arch_asm.S`, `arch_tick.c` |
| `hal/` (core hal) | 6 | 0.01% | 0 | 0.00% | Core HAL glue |
| **Subtotal: mini-tree Architecture** | **25,933** | **46.15%** | **5,118** | **48.07%** | **39.57% of 64 KB Flash / 24.99% of 20 KB RAM** |
| `drivers/` (6 device drivers) | 4,632 | 8.24% | 302 | 2.84% | `ssd1306` 1,174 B, `at24c02` 816 B, `sht30` 674 B, `mpu6050` 670 B, `relay` 652 B, `w25qxx` 646 B |
| `board_hal/` (ST LL adapters) | 12,383 | 22.04% | 96 | 0.90% | `hal_i2c` 3,773 B, `hal_spi` 3,547 B (+96 B RAM), `hal_tim` 2,216 B, `hal_uart` 1,571 B, `hal_gpio` 748 B, `hal_iwdg` 524 B, `hal_amp` 4 B |
| `stm32f1_periph/` (ST CMSIS + LL) | 2,201 | 3.92% | 0 | 0.00% | `system_stm32f1xx.c` + ST LL functions |
| `app/` + `startup_it.c` | 9,204 | 16.38% | 120 | 1.13% | Vector table (`304 B`) + C++ `app` wrappers & `main.cc` |
| `toolchain` (`newlib-nano/libgcc`) | 1,756 | 3.12% | 847 | 7.95% | C/C++ runtime & libc nano |
| `._user_heap_stack` + `*fill*` | 83 | 0.15% | 4,165 | 39.12% | `4,100 B` heap/stack + `65 B` RAM / `83 B` Flash alignment |
| **Total** | **56,192** | **100.00%** | **10,648** | **100.00%** | **85.74% of 64 KB Flash / 51.99% of 20 KB RAM** |

### Ceiling Conclusions on STM32F103C8T6 (64 KB Flash / 20 KB RAM)

1. **Flash is the primary bottleneck (85.74% used, 9,344 B left)**:
   - Adding each extra I2C/SPI device driver costs only **~650–1,175 B Flash / ~49 B RAM**.
   - Enabling a new peripheral class (`hal_*` + `vfs-*`) costs **~2–5 KB Flash** (e.g. `hal_i2c` + `vfs-i2c` vs `hal_iwdg` `524 B`). With `9,344 B` remaining, F103C8T6 can comfortably add ~6–10 more sensor drivers on existing I2C/SPI buses, or 1–2 additional light peripherals (e.g. `ADC`/`RTC`), before hitting the 64 KB ceiling.
2. **RAM has plenty of headroom (51.99% used, 9,832 B left)**:
   - Even with `4,100 B` reserved for heap/stack and `2,105 B` in `bus/` buffers, nearly half of the 20 KB SRAM remains free.
