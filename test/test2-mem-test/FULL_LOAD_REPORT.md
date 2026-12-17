# STM32F103C8T6 Full-Load Configuration & Renode Report

This report documents the full-load multi-device configuration on `STM32F103C8T6` (`64 KB Flash / 20 KB RAM`, `MinSizeRel / -Os`), running 4 cooperative C++ tasks (`xtask`), `bh_work_queue`, `mini-log` (`2048 B` ring buffer), 32 DTS nodes, and 11 active peripheral drivers.

## Memory Usage (`MinSizeRel`, `-Os`)

From `arm-none-eabi-size -A build_os/f103_app_test.elf`:

- **FLASH**: **`60,668 B / 65,536 B` (92.57%)** — `4,868 B` remaining
  - `.isr_vector`: `304 B`
  - `.ARM.exidx`: `8 B`
  - `.text`: `60,140 B`
  - `.init_array`: `104 B`
  - `.fini_array`: `4 B`
  - `.data`: `108 B`
- **RAM**: **`20,344 B / 20,480 B` (99.34%)** — `136 B` remaining
  - `.data`: `108 B`
  - `.bss`: `16,140 B`
  - `._user_heap_stack`: `4,096 B`

## Active Devices & Drivers (32 DTS Nodes / 11 Drivers)

| Device Label | Compatible | Bus / Parent | Role in Application |
| --- | --- | --- | --- |
| `led0` | `mt-gpios` | `GPIOC 13` | Heartbeat LED in `LedThread` |
| `gpio_buz` | `mt-gpios` | `GPIOC 14` | Buzzer GPIO output |
| `console` | `mt-uart-client` | `usart1` (`115200`) | Telemetry output in `ConsoleThread` |
| `spi_dev0` / `nor0` | `mt-w25qxx` | `spi1` | NOR Flash JEDEC ID read via `bh_work_queue` (`256 B` cache) |
| `eeprom0` | `mt-at24c02` | `i2c1` (`0x50`) | Boot counter persistence via `bh_work_queue` |
| `imu0` | `mt-mpu6050` | `i2c1` (`0x68`) | 6-axis accel/gyro sampling in `SensorThread` |
| `env0` | `mt-sht30` | `i2c1` (`0x44`) | Temperature / humidity sampling in `SensorThread` |
| `oled0` | `mt-ssd1306` | `i2c1` (`0x3C`) | `128×64` double-buffered OLED display in `DisplayThread` |
| `lux0` | `mt-bh1750` | `i2c1` (`0x23`) | Ambient light (lux) sampling in `SensorThread` |
| `extadc0` | `mt-ads1115` | `i2c1` (`0x48`) | 16-bit external ADC channel 0 sampling in `SensorThread` |
| `pwr0` | `mt-ina219` | `i2c1` (`0x40`) | Bus voltage / current / power sampling in `SensorThread` |
| `ioext0` | `mt-pcf8574` | `i2c1` (`0x20`) | 8-bit I2C GPIO expander write/readback in `SensorThread` |
| `buz0` | `mt-buzzer` | `gpio_buz` | Periodic beep toggle in `SensorThread` |
| `relay0` | `mt-relay` | `led0` | Temperature threshold alarm output in `DisplayThread` |
| `tim2` | `mt-tim` | `TIM2` | Hardware timer base instance |
| `iwdg0` | `mt-iwdg` | `IWDG` | Independent watchdog fed in `LedThread` (`1000 ms` timeout) |

## Layer Flash Footprint Breakdown (`build_os/f103_app_test.map`)

| Layer / Module | Flash (B) | Notes |
| --- | ---: | --- |
| `board_hal/` | 12,383 | ST LL hardware adapters |
| `app/` + `startup_it.c` | 10,639 | Vector table, 4 C++ coroutine threads, service classes |
| `vfs/` | 8,084 | `gpio`, `uart`, `spi`, `i2c`, `tim`, `iwdg` |
| `drivers/` | 8,068 | 11 peripheral drivers |
| `dts-gen` | 4,299 | Generated `board_probe.c` + `board_devtable.c` (32 nodes) |
| `toolchain` | 3,678 | `newlib-nano` / `libgcc` |
| `bus/` | 3,616 | `spi`, `i2c`, `uart` bus core & buffers |
| `board/` | 2,844 | Device/driver registry & lifecycle |
| `stm32f1_periph/` | 2,201 | ST CMSIS + LL |
| `mini-log/` | 1,530 | Ring buffer (`2048 B`) + formatter + port |
| `xtask/` | 1,202 | Cooperative scheduler & `x_sem_t` |
| `bh/` | 928 | Bottom-half `work_queue` |
| `algorithm/` | 382 | Ring/double buffer primitives |
| `core/` | 344 | Bare backend, tick, slot helpers |
| `system/` | 290 | `mini_tree_init()`, `mini_tree_start_with_schedule()` |
| `arch/` + `hal/` | 82 | Cortex-M3 glue & core HAL |

## Renode Verification

With `iwdg0` set to `status = "disabled"` for Renode (`stm32f103.repl` does not emulate `RCC:CSR LSIRDY`) and `renode/stm32f103_test.repl` providing `EchoI2CDevice` mocks for all 8 I2C addresses (`0x50`, `0x68`, `0x44`, `0x3C`, `0x23`, `0x48`, `0x40`, `0x20`), `usart1` outputs:

```text
!*[app] services started[telemetry] seq=1 T=0.00C avg=0.00C RH=0.00% lux=0 adc=0 V=0mV io=0x00 relay=0
```
