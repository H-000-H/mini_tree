# Peripherals & Device Matrix

> Inventory of hardware abstraction layers (HAL / VFS / bus) provided by the middleware, and how they relate to the `board/` device model and dtc-lite compile-time probes. Adding a peripheral requires a matching HAL + device-tree binding — see [driver_guide.md](driver_guide.md).

| Item | Content |
| :--- | :--- |
| **Audience** | Selecting peripherals / writing drivers |
| **Related** | [architecture.md](architecture.md) (§2.1 coverage) · [driver_guide.md](driver_guide.md) |

---

## 1. Device-Tree Bindings & Compile-Time Probes

All peripherals are matched at compile time via dtc-lite using device-tree nodes; the framework's `board_driver_probe_all` registers a driver only when a matching `compatible` exists in the device tree. No node = no driver compiled. See [driver_guide.md](driver_guide.md) §2.

| Category | Binding path `dt-bindings/` | Description |
| :--- | :--- | :--- |
| GPIO | `board/dt-bindings/gpio/gpio-parameter.h` | generic macros for pin / polarity |
| SPI | `board/dt-bindings/spi/spi-parameter.h` | generic macros for frame format / clock polarity |
| UART | `board/dt-bindings/uart/uart-parameter.h` | generic macros for baud / flow control |
| TIM | `board/dt-bindings/tim/tim-parameter.h` | generic macros for timer prescaler / channel |

---

## 2. HAL Matrix

| Peripheral | HAL path | Backend / Deps |
| :--- | :--- | :--- |
| GPIO | `hal/gpio/hal_gpio.{h,c}` | exposed via `vfs/gpio` |
| UART | `hal/uart/hal_uart.{h,c}` | depends on `bus/uart` |
| SPI | `hal/spi/hal_spi.{h,c}` | depends on `bus/spi` |
| I2C | `hal/i2c/hal_i2c.{h,c}` | depends on `bus/i2c` |
| CAN | `hal/can/hal_can.{h,c}` | depends on `bus/can` |
| I2S | `hal/i2s/hal_i2s.{h,c}` | depends on `bus/i2s` |
| USB | `hal/usb/hal_usb.{h,c}` | no `bus/usb`; 4 board hardware hooks + built-in TinyUSB Device backend (`hal_usb_tusb.c`) by default |
| TIM / PWM | `hal/tim/hal_tim.{h,c}` | exposed via `vfs/tim` |
| ADC / DAC / OPA | `hal/{adc,dac,opa}/hal_*.{h,c}` | exposed via `vfs/{adc,dac,opa}` |
| RTC / IWDG / WWDG | `hal/{rtc,iwdg,wwdg}/hal_*.{h,c}` | exposed via `vfs/{rtc,iwdg,wwdg}` |
| Flash | `hal/flash/hal_flash.{h,c}` | `vfs/flash` + `system/flash_bridge` for log/OTA |
| Ethernet | `hal/eth/hal_eth.{h,c}` | `vfs/eth` (L2 frames), lwIP via `net/port/ethif` |
| RNG / CRC | `hal/{rng,crc}/hal_*.{h,c}` | **HAL-Only** (no VFS; TLS uses `hal_rng_read` automatically) |
| AMP / Platform Safety | `hal/amp/hal_amp.{h,c}` · `hal/system/hal_platform_safety.{h,c}` | **HAL-Only** (multicore/IRQ/safe shutdown) |

> All HALs ship weak empty implementations so it builds without a board; every `.c` function documents `@note 平台内部约定`.

---

## 3. VFS Matrix

| Peripheral | VFS path | Deps |
| :--- | :--- | :--- |
| GPIO / TIM / RTC / IWDG / WWDG | `vfs/{gpio,tim,rtc,iwdg,wwdg}/` | matching `hal/*` |
| ADC / DAC / OPA | `vfs/{adc,dac,opa}/` | matching `hal/*` (`vfs-opa` uses optional `open`/`close` = `NULL`) |
| Flash | `vfs/flash/vfs-flash.{c,h}` | `hal/flash` (bridged to `mini-log` / `mini-ota` via `flash_bridge`) |
| Ethernet | `vfs/eth/vfs-eth.{c,h}` | `hal/eth` (zero lwIP dependency) |
| UART / SPI / I2C / CAN / I2S | `vfs/{uart,spi,i2c,can,i2s}/` | `hal/*` + `bus/*` (O(1) client handles) |
| USB device (CDC-ACM / ECM-RNDIS-NCM / HID) | `vfs/usb/vfs-usb.{c,h}` | `hal/usb` (built-in TinyUSB backend by default; disable `CONFIG_USB_TINYUSB` to override with a vendor stack) |

---

## 4. Bus Matrix

> Shared host/client pooling, type checks, refcounting, and async bridges live in [board/src/bus.c](../../board/src/bus.c), exposing O(1) typed `struct xxx_bus_client *` handles.

| Bus | Bus path | Notes |
| :--- | :--- | :--- |
| UART / SPI / I2C / CAN / I2S / USB | `bus/{uart,spi,i2c,can,i2s,usb}/` | unified on `board/src/bus.c` without vtables or `strcmp` |

---

## 5. Adding a New Peripheral

1. Add `dt-bindings/<name>.h` parameter macros (middleware-generic).
2. Write `hal/<name>/hal_<name>.{h,c}` (incl. weak empty implementation).
3. Write `vfs/<name>/vfs-<name>.{c,h}` (if exposed via VFS).
4. Write the `drivers/<chip>/` product driver (`DRIVER_REGISTER` + dtc-lite probe).
5. Add the node in the board `dtsi/` (or point to it with `mini_tree_register(DTSI ...)`).
6. Run `dtc-lite` to verify the compile-time probe hits.

See [driver_guide.md](driver_guide.md) for details.

---

## Related Docs

- [architecture.md](architecture.md) · [driver_guide.md](driver_guide.md) · [file_index.md](file_index.md)
