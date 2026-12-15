# mini_tree — Architecture Design Decisions

> A summary of the design decisions still in effect for the middleware shelf.
>
> Third-party attribution and licenses live in the root [NOTICE](../NOTICE) (Apache convention); this file is not a legal NOTICE.

| Item | Content |
| :--- | :--- |
| **Audience** | Anyone who needs to understand "why it is layered this way" |
| **Related** | [architecture.md](architecture.md) · [references.md](references.md) · [ecosystem.md](ecosystem.md) · [CHANGELOG.md](../CHANGELOG.md) · [NOTICE](../NOTICE) |

---

## Core Architecture Decisions

| # | Decision | Consequence |
| :---: | :--- | :--- |
| 1 | Decouple the middleware from vendor SDKs | Neutral HAL headers + weak `.c`; platform strong symbols + DTS |
| 2 | Hardware direct-inject | DTSI macros into structs; no enum mapping layer |
| 3 | Compile-time probe | `DRIVER_REGISTER` + dtc-lite static tables |
| 4 | Bus isolation by layering | upper layers reach hardware via device/vfs; direct HAL calls are caught in review |
| 5 | the unified interface triple-backend | FreeRTOS / RT-Thread / NULL, trimmed by Kconfig |
| 6 | Single C system backend | `system/` is pure C (no more C/C++ choice; the C++ command module lives in the standalone `lib/sys_cmd` submodule, `CONFIG_SYS_CMD` off by default) |
| 7 | Unified error codes | `status.h`'s self-owned `MINI_OK` / `MINI_ERR_*` (0 = success, negative = error, sector-based and extensible, no errno dependency) |

---

## Safety-Related Decisions

- `safe_state` + optional WDT (IWDG)
- `board_safety_register_shutdown` at probe time
- `ERR_PTR` (compile-time `ERR_BASE` in `status.h`, no linker script needed)
- Unified bus lifecycle (`board/src/bus.c`) + O(1) typed client handles (no `bus_controller_ops` vtable or `strcmp`)
- Optional `file_operations.open`/`init`/`close` (`NULL` auto-promotes to running after `probe`)
- `flash_bridge` (`system/include/flash_bridge.h`): forwards `mini-log` and `mini-ota` via `vfs-flash` `FLASH_CMD_*` ioctls to the single board `hal_flash` port

---

## Relationship with Platform Repos

| This repo | Platform repo (e.g. Heterogeneous-Multicore) |
| :--- | :--- |
| Generic middleware, docs, IDE stubs, placeholder DTS | SoC HAL, full dtsi, vendor `-I`, board bring-up & validation |

---

## Known Limitations

1. Without a vendor SDK, this repo can only do static analysis / empty-stub linking; peripherals cannot be validated standalone.
2. the unified interface priority number semantics vary with the backend.
3. `bus/usb` has been removed; a built-in TinyUSB Device backend is enabled by default (`CONFIG_USB_TINYUSB`). A board only implements the 4 hardware hooks in `hal_usb`; disabling the built-in backend lets a vendor stack override it.
4. The default `board.dts` has no real peripheral nodes.

---

## Author Preferences & Trade-offs

> **Not hard rules.** When in conflict with [service_spec.md](service_spec.md) / [fast_path.md](fast_path.md), the hard specs win.
>
> See [references.md](references.md) for selected references.

### Language Layering

| Layer | Preference | Trade-off |
| :--- | :--- | :--- |
| **Below the app layer** (HAL / Bus / VFS / board / core / the unified interface) | **C** by default; capable teams may use **Rust** | C has the cleanest link surface and fits vendor SDKs / weak symbols best. Rust suits teams with crisp boundaries willing to maintain FFI; it is not this repo's default path. |
| **App layer and above** (business services, UI, policy, toolchain side) | **C++** or **Rust** | Expressiveness and type constraints matter more (e.g. standalone `lib/sys_cmd`). The middleware body stays pure C and public headers avoid hard-binding a C++ runtime. |

The system layer and middleware body are pure C (`system/`); **the southbound stack remains C-ABI-first**.

### RTOS & OS Selection

| Option | Stance | Rationale |
| :--- | :---: | :--- |
| **FreeRTOS** | Preferred kernel | **Pristine**: clear scheduler & IPC model, closest to this repo's the unified interface shim; do not force in a second FreeRTOS when the platform (e.g. ESP-IDF) already has one. |
| **RT-Thread** | Optional | **Richest components** with soft-bound ecosystem (packages/device framework are optional); when coexisting with this repo's device model, drivers still go through mini_tree — do not mix two probe systems. |
| **Bare-metal `OS_BARE` + xtask** | Default for small systems | No scheduler overhead; cooperative, unfit for complex preemptive workloads. |
| **Zephyr** | **Not currently integrated** | A mature ecosystem with a complete device-tree model; however, **its dts-generated macro layer is deep — hard to trace after expansion and nearly impossible to debug on target**, one reason this repo prefers a plain Linux-style device tree + `dtc-lite` (which emits ordinary C static tables you can breakpoint and inspect). Its dts is rooted in the same idea as Linux's device tree, so if that model is needed, Linux itself is the direct reference. This repo's OS backends are currently bare-metal / mini-os / FreeRTOS / RT-Thread, and Zephyr is not yet on the integration roadmap (no Zephyr backend). |

See [backend_switching.md](backend_switching.md) for behavioral differences such as priority numbers and ISR critical sections.

### Toolchain & IDE

| Option | Stance | Rationale |
| :--- | :---: | :--- |
| **Cursor** / **VS Code** + clangd | **Recommended** | Fits this repo's `compile_flags.txt` / `ide/stubs`; smooth navigation, completion, diagnostics; AI-assisted middleware editing is productive. |
| **CLion** | **Recommended** | First-class CMake; strong C/C++ indexing and refactoring; good for large C/C++ repos. |
| **Qoder** and other modern AI IDEs | **Recommended** | Same category as Cursor: centered on modern language servers + AI integration, keeping pace with this repo's doc/multi-file refactor cadence. |
| **Zed** | **Recommended (coding only)** | Great clangd-based language service and fast editing; no integrated debug/flash — positioned as a pure code editor. |
| **CMake + Ninja/Make + GCC/Clang** | **Recommended** | The main path for building and generated artifacts (genconfig / dtc-lite). |
| **Keil Studio** (VS Code-based) | **Works (I've tried it)** | Fundamentally different from µVision: VS Code core + first-class CMake (CMSIS-Toolbox / cbuild), clangd extension available, official debug & cloud build kept; I verified the Keil Studio Pack plugin consumes this repo's CMake flow directly and runs (see [keil_integration.md](keil_integration.md) §2.1). |
| **Classic Keil 5**: **Keil µVision** | **Not provided, not followed up** | Nearly impossible to integrate cleanly; weak navigation/C++/AI. The simplest fallback is a **self-written/modified Python script generating `.uvprojx`** (a legacy idea, **no longer maintained**). See [keil_integration.md](keil_integration.md). |
| **ARMCC v5** | don't use | Too old; lacks modern C/GNU extensions. |

My habit: **write code in a modern editor, build firmware with CMake**; classic Keil µVision (**traditional Keil 5**) is **not provided and not followed up** in this repo, and isn't my main path — if a µVision project must be delivered, bring your own Python generator for `.uvprojx` (see [keil_integration.md](keil_integration.md)); that generator isn't maintained. **Keil Studio I've tried and it works directly** (VS Code core + first-class CMake, see [keil_integration.md](keil_integration.md) §2.1) — if you want Keil, use it.

### This Architecture in One Sentence

Borrow Linux/ESP's **layering & VFS mindset**, use FreeRTOS (or RT-Thread components) for **scheduling**, and this repo's dtc-lite for **compile-time, trimmable board description** (Linux-style device tree; the trade-off vs Zephyr's dts macrogen path is in the table above). On the dev side, avoid making Keil the main battlefield; stay on modern tools such as **Cursor / VS Code / CLion / Qoder / Zed (coding only)**.

---

## Related Documents

- [architecture.md](architecture.md) · [roadmap.md](roadmap.md) · [api_compatibility.md](api_compatibility.md) · [ecosystem.md](ecosystem.md)
- [references.md](references.md) · [backend_switching.md](backend_switching.md) · [keil_integration.md](keil_integration.md)
