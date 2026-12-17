# STM32F103C8T6 RAM Ceiling Report (98.98% RAM / 91.88% Flash)

This report records the RAM-exhaustion stress configuration on `STM32F103C8T6` (`64 KB Flash / 20 KB RAM`, `MinSizeRel / -Os`), built on top of the 4-coroutine C++ application in [`README.md`](README.md).

## Added Upper-Layer & Runtime RAM Buffers

Compared to the baseline (`59,960 B` Flash / `11,048 B` RAM), the following realistic upper-layer & runtime buffers were enabled:

| Addition | Location | RAM Delta | Notes |
| --- | --- | ---: | --- |
| Telemetry history ring (`256` samples) | [`app/telemetry/telemetry_bus.hh`](app/telemetry/telemetry_bus.hh) | `+4,096 B` | `256 × 16 B` sliding-window average for `sht30` / `mpu6050` |
| OLED `128×64` 1bpp double framebuffer | [`app/display/app_display.hh`](app/display/app_display.hh) | `+2,048 B` | `2 × 1,024 B` back/front framebuffers via `DISPLAY_CMD_FLUSH` |
| `mini-log` ring buffer (`512 B → 2048 B`) | [`board/config/bare.config`](board/config/bare.config) | `+1,536 B` | `CONFIG_MINI_LOG_RING_SIZE=2048` |
| SPI NOR Flash sector/page cache | [`app/sensor/app_sensor.hh`](app/sensor/app_sensor.hh) | `+1,024 B` | `nor_cache_[1024]` |
| UART protocol frame buffer | [`app/uart/thread/console-thread.hh`](app/uart/thread/console-thread.hh) | `+512 B` | `rx_frame_[512]` |
| Bare-metal queues enabled (`MAX_QUEUES=4`) | [`board/config/bare.config`](board/config/bare.config) | `0 B` static (`CONFIG_OS_BARE_MAX_QUEUES=4`) | Queue pool allocated on demand / unused buffers GC'd |

> Total Flash increased by only **`+256 B`** (`59,960 B → 60,216 B`), while RAM increased by **`+9,224 B`** (`11,048 B → 20,272 B`).

## Measured Totals (`MinSizeRel`, `-Os`)

- **FLASH**: **`60,216 B / 65,536 B` (91.88%)** — `5,320 B` remaining
- **RAM**: **`20,272 B / 20,480 B` (98.98%)** — `208 B` remaining (`.data` `108 B` + `.bss` `16,068 B` + `._user_heap_stack` `4,096 B`)

## Layer Footprint Breakdown (`60,216 B` Flash / `20,272 B` RAM)

Parsed from `build_os/f103_app_test.map` (exact match to `arm-none-eabi-size -A`):

| Layer / Module | Flash (B) | Flash % of Used | RAM (B) | RAM % of Used |
| --- | ---: | ---: | ---: | ---: |
| `app/` + `startup_it.c` | 10,837 | 18.00% | **8,208** | **40.49%** |
| `._user_heap_stack` + `*fill*` | 84 | 0.14% | 4,160 | 20.53% |
| `bus/` (`spi/i2c/uart`) | 2,542 | 4.22% | 2,105 | 10.38% |
| `mini-log/` (`RING_SIZE=2048`) | 1,530 | 2.54% | 2,076 | 10.24% |
| `board/` (`device/driver/bus/lifecycle`) | 4,458 | 7.40% | 1,188 | 5.86% |
| `vfs/` (`gpio/uart/spi/i2c/tim/iwdg`) | 11,752 | 19.52% | 1,016 | 5.01% |
| `toolchain` (`newlib-nano/libgcc`) | 3,694 | 6.13% | 847 | 4.18% |
| `drivers/` (6 device drivers) | 4,632 | 7.69% | 302 | 1.49% |
| `xtask/` (`coop/sem`) | 1,202 | 2.00% | 160 | 0.79% |
| `bh/` (`work_queue`) | 928 | 1.54% | 112 | 0.55% |
| `board_hal/` (ST LL adapters) | 12,383 | 20.56% | 96 | 0.47% |
| `system/` | 290 | 0.48% | 2 | 0.01% |
| `dts-gen` (`board_probe/devtable`) | 2,735 | 4.54% | 0 | 0.00% |
| `stm32f1_periph/` (ST CMSIS + LL) | 2,201 | 3.66% | 0 | 0.00% |
| `core/` (`bare/time/slot`) | 484 | 0.80% | 0 | 0.00% |
| `algorithm/` (`buffer`) | 382 | 0.63% | 0 | 0.00% |
| `arch/` (`cortex-m`) | 76 | 0.13% | 0 | 0.00% |
| `hal/` (core hal) | 6 | 0.01% | 0 | 0.00% |
| **Total** | **60,216** | **100.00%** | **20,272** | **100.00%** |

## Key Takeaway

Even with 22 DTS nodes, 6 active device drivers, 4 cooperative C++ business tasks, and a `2 KB` `mini-log` ring buffer, `mini-tree` architecture RAM is only **`6,659 B`** (`32.5%` of 20 KB SRAM), leaving **`~13.5 KB`** of SRAM available for upper-layer buffers (`8,208 B` in `app/` + `4,096 B` heap/stack).
