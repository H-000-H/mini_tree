# Frequently Asked Questions

> The most common pitfalls in build, linking, clangd, probe, and the unified interface switching.

| Item | Content |
| :--- | :--- |
| **Audience** | Everyone |
| **Related** | [getting_started.md](getting_started.md) · [problem_summary.md](problem_summary.md) · [backend_switching.md](backend_switching.md) · [ecosystem.md](ecosystem.md) |

---

## clangd / IDE

### Whole-file errors, `compiler_compat.h` not found

1. Did you open the **mini_tree root directory**?
2. Is there a subdirectory `compile_flags.txt` overriding the root config? (delete the subdirectory one)
3. Restart Clangd.

### `SYS_LOG backend not configured`

`config.h` (or `ide/stubs/config.h`) must define `CONFIG_SYS_LOG_USE_MINI_LOG` or `CONFIG_SYS_LOG_USE_ESP`.

### `device_id_t` / `DEV_ID_COUNT` Unknown

The dtc-lite generated headers are missing. The IDE relies on `ide/stubs/board_nodes.h`; for real builds, add the generated directory to `-I`.

### ETL / `etl/string.h` not found

ETL is the **upper-layer C++ base library** and is **no longer vendored**: `cmake/etl.cmake` fetches `MINI_TREE_ETL_VERSION` (20.48.1 by default) with FetchContent at configure time and then links it into `mini_tree`. For offline/intranet builds pass `-DMINI_TREE_ETL_LOCAL=ON -DMINI_TREE_ETL_LOCAL_DIR=<checkout>`.

If the IDE still reports `etl/string.h` not found: configure once so ETL lands under `${CMAKE_BINARY_DIR}/_deps/`, then refresh `compile_commands.json`; offline, make sure the `MINI_TREE_ETL_LOCAL_DIR` checkout contains `include/etl/`. See [ecosystem.md](ecosystem.md).

### Can Keil be the main IDE?

**This repo does not provide or follow up on traditional Keil 5 as a main IDE.** If a customer forces a project file, the fallback path is: after CMake generates the headers, use **Python to auto-generate the `.uvprojx`** (a similar approach existed long ago and is no longer maintained). For daily work, Cursor / VS Code / CLion / Qoder are just nicer; if you want Keil, go straight to Keil Studio (I've tried it and it works, see [keil_integration.md](keil_integration.md)).

---

## Build & Linking

### HAL calls always return `MINI_ERR_NOTSUPP`

The platform strong symbols are not linked in, so the middleware weak empty implementations are still used. Check the target source list and link order.

### `hal_usb_*` poisoned

The implementation file must `#define HAL_USB_IMPL` before `#include "hal_usb.h"`.

### Calling `hal_can_*` etc. reports poisoned

Use `can_bus_*` instead; only the bus implementation file defines `CAN_BUS_IMPL` (or the corresponding macro).

### `ERR_PTR` / linking fails on `ERR_SECTION_BASE`

Merge `error_symbols.ld` or have the platform provide an equivalent `PROVIDE(ERR_SECTION_BASE=…)`.

---

## Device Tree & Probe

### Many failures in `board_driver_probe_all`

Check the DTS `status`, whether clock properties expand to 0, whether `compatible` matches `DRIVER_REGISTER`, and whether dependency `deps` probe first.

### Changed a driver macro but the table did not change

Clean the build directory, make sure CMake depends on that `.c`, and let dtc-lite rerun. dtc-lite has no third-party dependencies (the old `lark` requirement was removed), so no extra install is needed.

---

## Runtime

### Bare-metal has no scheduling

Under `CONFIG_OS_BARE`, use `mini_tree_system_loop` + the bare-metal scheduler (`x_scheduler` / `x_task`, see `time_slice/task/xtask.h`). The scheduler is picked by the `Kconfig.mini_tree` "bare-metal scheduler" choice: `XTASK_NONE` (write your own `while(1)`) / `XTASK_COOP` (cooperative `xtask_coop.c`, default) / `XTASK_PREEMPT` (preemptive `xtask_preempt.c`, finished & compilable). Do not call `vTaskStartScheduler`.

### Priority behavior is inverted after switching RTOS

See [backend_switching.md](backend_switching.md): FreeRTOS and RT-Thread have opposite numeric priority semantics.

### Fails after reset, works after power-on

Check global constructors, WDT, peripheral clock gating, and link sections; the checklist is in [problem_summary.md](problem_summary.md).

---

## Related Documents

- [debug_monitor.md](debug_monitor.md) · [device_tree_porting.md](device_tree_porting.md)
- [usage.md](usage.md) · [ecosystem.md](ecosystem.md)
