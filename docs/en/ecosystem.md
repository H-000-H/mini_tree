# Building-Block Open-Source Ecosystem

> The mini_tree middleware core provides the device model, VFS/Bus/HAL, the unified interface and runtime services; it does **not** cram every capability into the core.
>
> Capability expansion follows a **link-as-a-block** model: link in the needed open-source library on demand, and supply configuration plus hardware glue through a board-level port.
>
> **`lib/` holds only the mini-os and mini-ota git submodules.** FreeRTOS, RT-Thread (including Nano) and every third-party library are registered by the board with `mini_tree_register(LIB <name> <local-path>)`; mini-tree does not bundle or fetch them. Closed-source middleware requiring paid commercial licenses is **not** integrated. Licenses live in each library and in [`NOTICE`](../NOTICE).

| Item | Content |
| :--- | :--- |
| **Audience** | Platform integrators, application developers, and anyone extending the ecosystem |
| **Related** | [architecture.md](architecture.md) · [getting_started.md](getting_started.md) · [../README.md](../README.md) · [../NOTICE](../NOTICE) |

---

## 0. All External Libraries Are Registered Explicitly

| Strategy | Behavior | Components |
| :--- | :--- | :--- |
| **Submodules (kept)** | Only mini-os / mini-ota under `lib/` | **mini-os**, **mini-ota** |
| **Local registration** | `mini_tree_register(LIB <name> <local-path>)`; `add_subdirectory` and link the target it defines | FreeRTOS, RT-Thread / Nano, LVGL, cJSON, littlefs, FatFs, coreMQTT… |
| **Internal adapters** | Only what mini-tree's net/USB/OTA really uses | lwIP, coreMQTT, coreHTTP, Mbed TLS, TinyUSB |

Implementation: `mini_tree_dep_get()` in `cmake/dep_fetch.cmake` looks up the `LIB`-registered path and fails clearly when missing. **No network fetching.**

---

## 1. Why Blocks

| Principle | Meaning |
| :--- | :--- |
| **Open-source blocks** | All open source; re-check each library's `LICENSE` before commercial use |
| **All external libraries are explicit** | The board must provide a local path; nothing is built or fetched unless registered |
| **Core stays lean** | The middleware never binds a vendor SDK, nor forces GUI / filesystems in |
| **Link on demand** | Only registered libraries are `add_subdirectory`'d and linked |
| **One entry point** | `mini_tree_register(LIB ...)`; no per-library `cmake/<name>.cmake` |
| **Board supplies the port** | Config headers (e.g. `lv_conf.h`, `lwipopts.h`) and diskio/SPI/display-flush glue come from the platform |

```
┌──────────────────────────────────────────────────────────┐
│  App / product strategy (pick blocks: net? GUI? OTA? FS?) │
└────────────────────────────┬─────────────────────────────┘
                             │ mini_tree_register(LIB ...)
┌────────────────────────────▼─────────────────────────────┐
│  OS kernel + external libraries (all local paths)          │
└────────────────────────────┬─────────────────────────────┘
                             │ device / ioctl / EventBus
┌────────────────────────────▼─────────────────────────────┐
│  mini_tree core: board · vfs · bus · hal · system  │
└────────────────────────────┬─────────────────────────────┘
                             │ board DTS + strong-symbol HAL
┌────────────────────────────▼─────────────────────────────┐
│  Chip SDK / pins / Flash layout / display & NIC hardware   │
└──────────────────────────────────────────────────────────┘
```
(Layering: app picks blocks → infrastructure lib/Fetch → core → board hardware.)

To add more **open-source** libraries, call `mini_tree_register(LIB <name> <local-path>)` from your product CMake. The library's own top-level `CMakeLists.txt` builds it; mini-tree only does `add_subdirectory` and links its target.

---

## 2. Integrated Open-Source Libraries

Grouped by capability. Versions come from the local sources registered by the board; mini-tree pins nothing and downloads nothing.

### 2.1 Kernels & Scheduling (Infrastructure)

| Library | Path | Version | Role | Integration |
| :--- | :--- | :--- | :--- | :--- |
| mini-os | `lib/mini-os` submodule | from submodule | Minimal RTOS kernel (Cortex-M only) | `LIB mini-os <path>` |
| FreeRTOS | local path | board-provided | RTOS kernel, uses its top-level CMake | `LIB freertos <path>` |
| RT-Thread / Nano | local path | board-provided | RTOS kernel with standard/Nano auto-detection | `LIB rt-thread <path>` / `LIB rt-nano <path>` |
| (Bare metal) | `time_slice/task` | — | Cooperative scheduling (default) | no RTOS registered |

### 2.2 Connectivity & Protocols

| Library | Path | Version | Role | Integration |
| :--- | :--- | :--- | :--- | :--- |
| TinyUSB | local path | board-provided | USB Device stack (built-in backend by default) | `LIB tinyusb <path>` + `CONFIG_USB_TUSB_MCU` / `CONFIG_USB_TUSB_DCD_SRC` (board only implements the 4 hardware hooks in `hal_usb`) |
| lwIP | local path | board-provided | TCP/IP | `LIB lwip <path>` + `lwipopts.h` |
| coreMQTT | local path | board-provided | MQTT client | `LIB coremqtt <path>` + `core_mqtt_config.h` |

### 2.3 HMI & Input

| Library | Path | Version | Role | Integration |
| :--- | :--- | :--- | :--- | :--- |
| LVGL | local path | board-provided | Color GUI | `LIB lvgl <path>` + `lv_conf.h` |
| u8g2 | local path | board-provided | Monochrome/OLED | `LIB u8g2 <path>` |
| MultiButton | local path | board-provided | Multi-button state machine | `LIB multibutton <path>` |

### 2.4 Logging

| Library | Path | Version | Role | Integration |
| :--- | :--- | :--- | :--- | :--- |
| EasyLogger | local path | board-provided | Logging | `LIB easylogger <path>` |

### 2.5 OTA / Bootloader

| Library | Path | Version | Role | Integration |
| :--- | :--- | :--- | :--- | :--- |
| mini-ota | `lib/mini-ota` submodule | from submodule | Bootloader + OTA (`bootutil` + `algorithm` CRC/SHA/AES) | `LIB mini-ota <path>` or the submodule path + `CONFIG_MINI_OTA` |

---

## 3. Typical Block Combinations (Examples)

| Product Form | Suggested Blocks |
| :--- | :--- |
| Bare-metal instrument / small display | OS_BARE + u8g2 or LVGL (via `ui/` glue layer + `DISPLAY_CMD_*`) + MultiButton + EasyLogger |
| Networked sensor | FreeRTOS/RTT + lwIP + coreMQTT |
| USB mass storage / NIC | TinyUSB (+ optionally) FatFs / lwIP |

---

## 4. Adding a New Block

1. Call `mini_tree_register(LIB <name> <local-path>)` from the top level; the directory must contain a top-level `CMakeLists.txt`.
2. The library defines the target `<name>` or `<name>::<name>`; mini-tree does `add_subdirectory` and links it.
3. Only libraries that mini-tree itself uses need an extra `cmake/<name>.cmake` adapter.
4. Update `README` / this doc / [`NOTICE`](../NOTICE); the product project supplies the port.

Policy: **open source only; everything is registered locally, with no network fetch and no vendored third-party sources.**

---

## 5. Boundary with the Middleware Core

- **Allowed**: Call open-source library APIs from applications or board services; cooperate with the middleware via `device_*` / EventBus.
- **Avoid**: Hard-binding a GUI implementation in `vfs/` / `bus/` public headers, or leaking vendor HAL typedefs into the middleware public API.
- **Southbound**: Flash/display/NIC still touch hardware through board-level HAL or port callbacks, keeping "hardware direct-inject, middleware never binds an SDK".
- **UI glue layer (not inside mini_tree)**: LVGL / u8g2 flush callbacks go through the unified entry point `<project>/ui/display/display_ui_bridge.h`, which calls `device_ioctl(DISPLAY_CMD_*)` to reach display hardware; no direct `bus_*` / `hal_*` calls — swapping displays only requires changing the device pointer. LVGL / u8g2 are registered by the board with `LIB`; the middleware is not aware of the UI layer.

The 39 product drivers live in `drivers/<chip>/{include,src}`; they are part of the ecosystem but follow this repo's `DRIVER_REGISTER` contract and stay independent of the block libraries.

---

## 6. Acknowledgements

mini_tree's block ecosystem stands on the shoulders of many open-source authors and communities. Thanks (in no particular order):

| Project | Upstream | What We Thank Them For |
| :--- | :--- | :--- |
| FreeRTOS | Amazon FreeRTOS / FreeRTOS.org | Real-time kernel |
| RT-Thread | RT-Thread team | Homegrown RTOS and component ecosystem |
| TinyUSB | Ha Thach & contributors | Portable USB stack |
| lwIP | Savannah / lwIP community | Lightweight TCP/IP |
| coreMQTT | FreeRTOS / Amazon | Embedded MQTT |
| SFUD / EasyFlash / FlashDB / EasyLogger | armink & contributors | Flash drivers & logging toolchain |
| littlefs | littlefs-project | Power-loss-safe filesystem |
| FatFs | ChaN | General-purpose FAT filesystem |
| MCUBoot | MCUBoot, Zephyr & contributors | Secure boot & upgrade |
| LVGL | kisvegabor & LVGL community | Embedded GUI |
| u8g2 | olikraus & contributors | Monochrome display library |
| MultiButton | 0x1abin & contributors | Button state machine |

If a credit is missing or a license statement is wrong, feel free to open an Issue / PR. Full copyright and license statements are governed by the files inside each component and by [`NOTICE`](../NOTICE).
