# Top-Level Documentation Summary

> A consolidated bilingual navigation after de-duplicating scattered docs. This is a **summary**, not the full index: each entry gives key points and priority; details are in the cross-reference links.

| Item | Content |
| :--- | :--- |
| **Audience** | Everyone (especially first-time integrators) |
| **Related** | [docs/en/README.md](README.md) (full index) · [README.md](../README.md) (repo entry) |

---

## 0. One-Line Overview

- **English**: Platform-agnostic embedded middleware using a Linux-style Device Tree & Driver Model to provide consistent peripheral access across Bare-Metal / mini-os / FreeRTOS / RT-Thread; no forced OS abstraction (upper layers use each kernel's native API); zero vendor SDK lock-in.

Key terms kept verbatim: `Device Tree (DTS/DTSI)`, `DRIVER_REGISTER`, `dtc-lite`, `the unified interface (mini_backend.h; backends selected with CONFIG_OS_BARE / CONFIG_OS_MINI_OS / CONFIG_OS_FREERTOS / CONFIG_OS_RTTHREAD)`, `VFS`, `BUS`, `HAL`, `EventBus`, `BH_WORK_QUEUE`.

---

## 1. By Topic

### 1.1 Getting Started & Concepts

| Document | English Title / Key Points | Priority | Links |
| :--- | :--- | :---: | :--- |
| `usage.md` | Terminology + reading paths | P2 | [en](usage.md) |
| `getting_started.md` | Dependencies (CMake ≥ 3.20, Python stdlib, bundled `kconfiglib`), Kconfig dual-track, CMake integration, two-phase boot, clangd | **P0** | [en](getting_started.md) |
| `faq.md` | FAQ (regenerate artifacts, magic-number injection, …) | P2 | [en](faq.md) |
| `architecture.md` | Layering `app→board→vfs→bus→hal(weak)→vendor`, data flow, boot sequence | **P0** | [en](architecture.md) |
| `patterns.md` | Key mechanisms anatomy: mini_pre_execution chain / two-phase boot / compile-time probe table / xtask scheduling / BH work queue bottom halves / SPSC lock-free channel / dev_lifecycle / non-blocking state machines | P1 | [en](patterns.md) |
| `ecosystem.md` | Explicit external-library registration: `mini_tree_register(LIB ...)`; `lib/` keeps only the mini-os / mini-ota submodules; no network fetching | **P0** | [en](ecosystem.md) |

### 1.2 Porting

| Document | English Title / Key Points | Priority | Links |
| :--- | :--- | :---: | :--- |
| `device_tree_porting.md` | **Device-tree topic guide**: dtc-lite pipeline, node templates, board DTS, generated artifacts, driver wiring, CMake injection (`mini_tree_register(DTS ...)` / `MINI_TREE_BOARD_PORT`; dtsi inferred automatically), verification, troubleshooting. Covers the device tree only; HAL / boot / application integration live in `porting/`. In practice porting usually needs only DTS + HAL changes | **P0** | [en](device_tree_porting.md) |
| `driver_guide.md` | DTS layout, `dtc-lite` pipeline, `DRIVER_REGISTER`, compatible props, `board_*` runtime API, remove lifecycle | **P0** | [en](driver_guide.md) |
| `peripherals.md` | Peripheral compatible / ioctl overview | P1 | [en](peripherals.md) |
| `usb_tusb_port.md` | USB Device subsystem & board porting (built-in TinyUSB backend / `hal_usb` contract) | P1 (USB) | [en](usb_tusb_port.md) |
| `amp.md` | Dual-core heterogeneous AMP | P2 | [en](amp.md) |
| `lib/mini-os/docs/mini-os.md` | In-tree mini-os kernel: scheduler/time wheels/PI/heap/port/three-tier config/integration wiring/memory figures | P1 | [en](../../lib/mini-os/docs/mini-os.md) |
| `backend_switching.md` | OS backend switching (`LIB freertos` / `rt-thread` / `rt-nano` / `mini-os`; no registration means bare-metal; priority semantics vary by backend) | P1 | [en](backend_switching.md) |
| `net.md` | Network protocol stack glue: coreMQTT v5 thin wrapper / TCP / transport adapter / PPP·USB NIC / `NET_*` error codes | P1 (network) | [en](net.md) |

### 1.3 Application & Coding

| Document | English Title / Key Points | Priority | Links |
| :--- | :--- | :---: | :--- |
| `service_spec.md` | App-layer do's/don'ts; `device_find` returns `ERR_PTR` → use `IS_ERR`; two-phase boot | **P0** | [en](service_spec.md) |
| `app_cpp_guide.md` | Upper-layer C++ restrictions (native std only, fixed-size, forbidden) | P1 (C++) | [en](app_cpp_guide.md) |
| `coding_style.md` | Linux kernel coding style (`.clang-format` = the kernel's official config: tab = 8, 100 columns, `BreakBeforeBraces: Linux`, pointer attached to the name) + layered `.clang-tidy` | **P0** | [en](coding_style.md) |
| `runtime_services.md` | EventBus / BH work queue / System Runtime / Buffer | P1 | [en](runtime_services.md) |
| `fast_path.md` | ISR / hot-path red lines (no printf/mutex/malloc/heavy logic) | **P0** (drivers) | [en](fast_path.md) |
| `can_hook.md` | CAN protocol superset hooks | P2 | [en](can_hook.md) |
| `memory_footprint.md` | Memory/flash baseline (flash total; different metric from CHANGELOG's RAM floor) + trimming knobs | P2 | [en](memory_footprint.md) |
| `api_compatibility.md` | API stability surface (stability promise) | P2 | [en](api_compatibility.md) |

### 1.4 Debug, Design & History

| Document | English Title / Key Points | Priority | Links |
| :--- | :--- | :---: | :--- |
| `debug_monitor.md` | Logging (`MT_LOG_*`/`MT_DRV_LOG_*`), generated artifacts, `compile_commands.json`, clangd | P1 | [en](debug_monitor.md) |
| `keil_integration.md` | Keil Studio supported / classic µVision not recommended | P2 (IDE) | [en](keil_integration.md) |
| `design_decisions.md` | Design decisions still in force | P1 | [en](design_decisions.md) |
| `references.md` | External references (ESP VFS / FreeRTOS / Linux / RTT / LVGL / Qt) | P2 | [en](references.md) |
| `problem_summary.md` | Historical problem timeline | P2 | [en](problem_summary.md) |

### 1.5 Planning, Index & Toolchain

| Document | English Title / Key Points | Priority | Links |
| :--- | :--- | :---: | :--- |
| `file_index.md` | Source navigation (directory → module map) | P1 | [en](file_index.md) |
| `roadmap.md` | Roadmap & todo list | P2 | [en](roadmap.md) |
| `tools_guide.md` | `dtc-lite` / `genconfig` / `menuconfig` / `gen_compile_db` usage; `dtc-lite` supports `-I`/`-D` | **P0** (toolchain) | [en](tools_guide.md) |
| `board_linux_vs_device_model.md` | generic: mini_tree device model vs Linux comparison | P2 | [en](board_linux_vs_device_model.md) |

---

## 2. Quick Index by Priority

- **P0 (Must-read)**: `getting_started.md` · `architecture.md` · `ecosystem.md` · `device_tree_porting.md` · `driver_guide.md` · `service_spec.md` · `coding_style.md` · `fast_path.md` · `tools_guide.md`
- **P1 (As-needed)**: `patterns.md` · `peripherals.md` · `usb_tusb_port.md` · `lib/mini-os/docs/mini-os.md` · `backend_switching.md` · `app_cpp_guide.md` · `runtime_services.md` · `debug_monitor.md` · `design_decisions.md` · `file_index.md`
- **P2 (Deep-dive)**: `usage.md` · `faq.md` · `amp.md` · `can_hook.md` · `memory_footprint.md` · `api_compatibility.md` · `keil_integration.md` · `references.md` · `problem_summary.md` · `roadmap.md` · `board_linux_vs_device_model.md`

---

## 3. Key Facts at a Glance

| Topic | English |
| :--- | :--- |
| Product drivers | 39, in `drivers/<chip>/{include,src}`, GLOB-scanned |
| OS backends | bare-metal (default, `XTASK_COOP`) / `LIB mini-os` / `LIB freertos` / `LIB rt-thread` / `LIB rt-nano` |
| Targets | Cortex-M0/M0+/M3/M4F/M7 · RISC-V 32-bit · dual-core AMP |
| Peripheral coverage | Bus-based 5 (SPI/I2C/I2S/UART/CAN; USB is a separate Device subsystem) · Bus-less VFS 10 (GPIO/ADC/DAC/OPA/TIM/RTC/IWDG/WWDG/FLASH/ETH) · HAL-Only: AMP/RNG/CRC/Platform Safety/**SDIO (reserved)** |
| Error codes | `MINI_OK=0`; `MINI_ERR_*` (full name, see `status.h`); `device_find` failure returns `ERR_PTR` not `NULL` |
| Build | CMake ≥ 3.20; dtc-lite has no third-party deps; bundled `kconfiglib` 14.1.0; magic numbers injected as `-D` at configure time; no third-party C++ library |

---

## 4. Documentation Conventions

- Each topic document includes: title + summary, audience/prerequisites, table of contents (for long docs), body (tables and commands first), related-document links.
- Paths and symbols in back-ticks; error codes as full `MINI_ERR_*`; technical terms kept verbatim (e.g. `Device Tree`, `the unified interface`, `VFS`).
- New docs go into `docs/cn/` and `docs/en/` bilingually; the root keeps only `README` / `CHANGELOG` / `CONTRIBUTING` and legal files.

---

## Related Documents

- [docs/en/README.md](README.md) (full index) · [README.md](../README.md) · [CHANGELOG.md](../CHANGELOG.md)
