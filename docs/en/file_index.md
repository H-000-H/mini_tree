# File Index

> Middleware source navigation (excluding the `lib/**` brick tree). Paths are relative to the repo root. Optional bricks may live only in the Fetch cache — see [ecosystem.md](ecosystem.md).

| Item | Content |
| :--- | :--- |
| **Audience** | Locating files / code review |
| **Related** | [architecture.md](architecture.md) · [design_decisions.md](design_decisions.md) |

---

## Top Level

| Path | Description |
| :--- | :--- |
| `CMakeLists.txt` | static lib `mini_tree`, genconfig, dtc-lite, magic defs, source set |
| `Kconfig.mini_tree` | public config tree (in git) |
| `Kconfig.non_esp` / `Kconfig.projbuild` | non-ESP / ESP-IDF entry (each sources `Kconfig.mini_tree`) |
| `.config` | feature-trim dotfile |
| `compile_flags.txt` / `.clangd` | clangd compilation database |
| `.clang-format` · `.clang-format-ignore` · layered `.clang-tidy` | code style: formatting + naming rules; suggested at app layer, enforced below |
| `porting/` | Unified porting hub, `template/`, and `CHECKLIST.md` |
| `LICENSE` / `NOTICE` | Apache-2.0 full text / third-party attribution |
| `.gitignore` | build artifacts & local IDE noise (aligned with platform repos) |
| `README.md` / `CHANGELOG.md` / `CONTRIBUTING.md` | entry, changelog, contributing (kept at root per OSS convention) |
| `docs/` | all topical docs (see README.md) |

> Build is generic CMake: HAL ships weak empty implementations, and the board injects its device tree and external libraries via `mini_tree_register(DTS/DTSI/LIB ...)`. ESP-IDF component path: [getting_started.md](getting_started.md) §4.2.

---

## board/ (Device Model & Device Tree)

| Path | Description |
| :--- | :--- |
| `include/device.h` | device model, properties, lock-holding VFS wrappers |
| `include/driver.h` | `DRIVER_REGISTER`, `board_driver_probe_all` |
| `include/bus.h` | Unified bus lifecycle / pool / async bridge (`bus.c`) |
| `include/dev_lifecycle.h` | driver I/O lifecycle |
| `include/board_config.h` | capacity macro aggregation, `dt_config_gen` / `config.h` |
| `src/board_device.c` | device instances and lookup |
| `src/board_driver.c` | probe scheduling, safety-hw registration |
| `src/bus.c` | controller table |
| `src/dev_lifecycle.c` | lifecycle implementation |
| `dts/board.dts` | **placeholder** DTS; override with `mini_tree_register(DTS ...)` |
| `dtsi/example-soc.dtsi` | generic example (cpus/soc/gpio/uart template); override with `mini_tree_register(DTSI ...)` |
| `dt-bindings/` | parameter macros shared by middleware |

---

## hal / vfs / bus

Peripheral matrix: see [architecture.md §2](architecture.md#2-module-responsibilities).

Naming convention:

- HAL: `hal/<name>/hal_<name>.{h,c}`
- VFS: `vfs/<name>/vfs-<name>.{c,h}`
- Bus: `bus/<name>/<name>_bus.{c,h}`

Also: `hal/amp`, `hal/rng`, `hal/crc`, `hal/opa`, `hal/eth`, `hal/system`, `hal/paths.cmake`.

---

## core / interrupt / system

| Path | Description |
| :--- | :--- |
| `core/include/status.h` | `MINI_ERR_*`, `ERR_PTR` |
| `core/include/compiler_compat.h` | portable attributes & mem API |
| `core/include/event_bus.h` | event bus |
| `core/include/system_log.h` | logging |
| `core/src/*.c` | implementations above |
| `core/include/mini_backend.h` | the unified interface master header |
| `core/src/mini_backend_{bare,mini_os,freertos,rtthread}.c` | four backends |
| `bh/work_queue.{c,h}` | Bottom-half work queue (optional, `CONFIG_BH_WORK_QUEUE`) |
| `system/` | init, safe_state, `flash_bridge` (forwards log/ota via `vfs-flash` ioctl, pure C) |
| `lib/sys_cmd/` | standalone C++ command dispatcher submodule (`CONFIG_SYS_CMD`, off by default) |
| `time_slice/task/xtask*.{c,h}` | bare-metal scheduler |

---

## tools / ide / Others

| Path | Description |
| :--- | :--- |
| `tools/dts/dtc-lite.py` · `tools/dts/dtc_lite/` | device tree compiler package |
| `tools/kconfig/genconfig.py` | Kconfig → `config.h` |
| `tools/gen/gen_magic_defs.py` | scan `MINI_MAGIC_REGISTER` → `-DMINI_IOTCAL_MAGIC_*` |
| `ide/stubs/` | generated-header stubs for clangd |
| `drivers/<chip>/` | **39** product drivers (`include/` + `src/`, `DRIVER_REGISTER` + dtc-lite compile-time probe); e.g. `w25qxx`, `st7789`, `ssd1306`…; no legacy `drivers/flash` |
| `vfs/can/vfs-can.{c,h}` | CAN VFS (`can_hook` call sites; declarations & weak impls in `hal/can/hal_can.{h,c}`) |
| `algorithm/buffer/` | ring & double buffers |
| `cmake/*.cmake` | `mini_tree` (registration/codegen), `dep_fetch` (local path resolution), `freertos` / `rtthread`, net/USB internal adapters, `esp_idf` |

---

## net/ (Network Protocol Stack Glue)

| Path | Description |
| :--- | :--- |
| `port/ethif/ethif.{c,h}` | On-chip Ethernet lwIP netif adapter (`net -> vfs/eth -> hal_eth`) |
| `port/pppif/pppif.{c,h}` | PPP netif adapter for lwIP |
| `port/usb/usbethif.{c,h}` | TinyUSB CDC-NCM/RNDIS netif adapter for lwIP |
| `port/tcp/tcp_client.{c,h}` · `tcp_server.{c,h}` | TCP client & server |
| `port/tls/tls_client.{c,h}` | mbedTLS `altcp_tls` client (prefers `hal_rng_read`) |
| `port/http/` · `port/https/` | coreHTTP v3 plain/TLS clients |
| `port/mqtt/` · `port/mqtts/` · `port/mqtt_broker/` | coreMQTT v5 client / MQTTS / lightweight broker |
| `port/transport_glue/transport_glue.{c,h}` | `network_transport_*` adapter |
| `port/net_error.h` | `NET_OK` / `NET_ERR_*` error code system |

---

## UI Library Glue Layer (moved out of this repo)

> `ui/` no longer lives in mini_tree; it sits at the **project top level** (`<project>/ui/`):
> the unified bridge header `ui/display/display_ui_bridge.h` plus concrete ports such as
> `ui/lvgl/`, touching display hardware only through `device_ioctl(DISPLAY_CMD_*)`.
> Other libraries are registered by the board with `mini_tree_register(LIB ...)`; the middleware is not aware of the UI layer.

> `lib/` status: keeps **mini-os**, **mini-ota**, and **sys_cmd** submodules (`coreHTTP`/`coreMQTT` opted in as needed); FreeRTOS, RT-Thread (including Nano), TinyUSB, lwIP and other third-party libraries are all registered locally by the board with `mini_tree_register(LIB ...)`.

---

## List All Source Files

```bash
find . -type f \( -name '*.c' -o -name '*.h' -o -name '*.cpp' -o -name '*.hpp' \) \
  ! -path './lib/*' ! -path './build/*' | sort
```

The command above lists middleware sources (excluding bricks and build output).

---

## Related Docs

- [architecture.md](architecture.md) · [driver_guide.md](driver_guide.md) · [ecosystem.md](ecosystem.md)
