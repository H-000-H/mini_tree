# mini-tree

平台无关的嵌入式 C 中间件。编译期设备树 + 静态驱动模型 + 可选 OS 后端（裸机 / mini-os / FreeRTOS / RT-Thread），应用层直接用各内核原生 API，不被迫套一层 OS 抽象。

[English](#english) · [中文](#中文)

---

<a id="english"></a>

## English

### What it is

- **Device tree at configure time.** `tools/dts/dtc-lite.py` parses board `.dts`/`.dtsi` and generates `board_nodes.h`, `board_devtable.h/.c`, `board_probe.c`, `board_handles.h`, `dt_config_gen.h` and `dt_used_drivers.txt`. Device lookup, probe tables and lock slots are all compile-time; no runtime `strcmp`.
  Disabled nodes (`status = "disabled"`) are removed along with their whole subtree through the parent chain, including probe entries, lock slots and driver source selection. `DTC_GEN_COUNT_*` is emitted explicitly (including `0`), so pool capacities really collapse to zero.
- **Static device / driver model.** `struct device` holds the compiled node, `file_operations`, a per-device recursive lock, lifecycle I/O state and an O(1) `bus_host` pointer. `open`/`init`/`close` are optional — a driver that fully initializes in `probe()` can leave them `NULL` and enters `DEVICE_STATUS_RUNNING` automatically. `DRIVER_REGISTER_WEAK` lets a board override an in-tree driver name without patching VFS sources.
- **Unified bus lifecycle.** `board/src/bus.c` plus `bus/{spi,i2c,uart,can,i2s}` share host/client pools, parent-child type checks, idempotent pointer registration, exclusive/shared refcounting andirq-safe async bridges, exposing typed O(1) `struct xxx_bus_client *` handles with no vtable.
- **Option-in subsystems.** Everything beyond the core runtime defaults to off in Kconfig: `SYSTEM`, `EVENT_BUS`, `BH_WORK_QUEUE`, `USB`, lwIP/TLS/HTTP/MQTT, OTA, `SYS_CMD`. Mutex/semaphore pools default to 0 and are instantiated only when actually required (e.g. lwIP without `SYSTEM`).
- **Four OS backends.** `core/src/mini_backend_{bare,mini_os,freertos,rtthread}.c`, selected by `CONFIG_OS_*`. Bare metal uses the cooperative/preemptive `time_slice/task` scheduler; RTOS backends hand off to the kernel scheduler via `mini_tree_start_with_schedule()`.
- **Thin HAL + real arch assembly.** All `hal_*.c` are weak stubs for the board to override with strong symbols in an OBJECT library. `arch/{arm/cortex-m,riscv,esp,stub}` provides critical sections, WFI and tick primitives. ESP-IDF uses the component path (`cmake/esp_idf.cmake`, `Kconfig.projbuild`, `idf_component.yml`).
- **USB Device.** Optional TinyUSB backend (`CONFIG_USB=y` + `CONFIG_USB_TINYUSB=y`) provides CDC-ACM / HID / CDC-ECM-RNDIS-NCM through VFS with a default composite descriptor. The board implements 4 hardware hooks in `hal_usb.c` and calls `hal_usb_irq_handler()` from its USB ISR; turning TinyUSB off lets a vendor stack override the `hal_usb_*` protocol hooks. **USB is off by default.**
- **Unified flash bridge.** One `hal_flash` port plus DTS `mt-flash` partitions serves `vfs-flash`, `mini-log` and `mini-ota` via `mini_log_flash_bind_dev()` / `mini_ota_flash_bind_devs()` and `FLASH_CMD_*` ioctls.
- **No linker-script hack.** `ERR_PTR`/`IS_ERR`/`PTR_ERR` in `core/include/status.h` encode errors via compile-time `ERR_BASE` (`(uintptr_t)(-(intptr_t)4096)`); no `error_symbols.ld` needed.

### Directory layout

| Directory | Responsibility |
| :--- | :--- |
| `arch/` | Architecture assembly and tick sources (`arm/cortex-m`, `riscv`, `esp`, `stub`) |
| `core/` | Status codes, critical sections, time, slot bitmap, EventBus, backend dispatch |
| `hal/` | Weak HAL contracts (`gpio`, `spi`, `i2c`, `uart`, `can`, `i2s`, `usb`, `tim`, `adc`, `dac`, `opa`, `rtc`, `iwdg`, `wwdg`, `flash`, `eth`, `rng`, `crc`, `amp`, `system`) |
| `board/` | Device/dev_lifecycle/driver/bus core, DTS fragments (`dtsi/`) and dt-bindings |
| `bus/` | Protocol bus layers (`spi`, `i2c`, `uart`, `can`, `i2s`) |
| `vfs/` | Device VFS drivers (`file_operations` + `ioctl`) |
| `drivers/` | External IC drivers (AHT20, W25QXX, ST7789, SHT30, …) |
| `system/` | Two-stage startup (`system_init`), safe shutdown (`safe_state`), flash bridge |
| `time_slice/` | Bare-metal cooperative / preemptive task scheduler (`xtask`) |
| `bh/` | Interrupt bottom-half work queue |
| `algorithm/` | Buffers (SPSC FIFO, double buffer, ring) |
| `net/` | lwIP ports (`ethif`, `usbethif`, `pppif`), TCP/TLS/HTTP/MQTT glue |
| `lib/` | Local optional libraries (`mini-os`, `mini-ota`, `sys_cmd`) |
| `mini-log/` | Crash / console / flash ring logger |
| `cmake/` | Build modules, cross toolchain and dependency adapters |
| `tools/` | `dts/dtc-lite.py`, `kconfig/`, `gen/`, `deps/`, `gen_docs_html.py` |
| `porting/` | [Porting hub (EN)](porting/en/README.md) / [中文](porting/README.md), ready-to-copy [template/](porting/template/), [checklist](porting/en/CHECKLIST.md), [CH32V307 example](porting/examples/ch32v307/) |
| `docs/` | [Unified Offline HTML Portal](docs/index.html) · [English](docs/en/SUMMARY.md) / [中文](docs/cn/SUMMARY.md) |
| `test/` | Integration firmware and 9-backend test matrix ([TEST.md](test/TEST.md)) |
| `ide/` | Editor stubs |

### Integrate in 3 steps

1. Copy [porting/template/](porting/template/) into your project root. Set `MINI_TREE_DIR`, `MINI_TREE_BOARD_PORT` and `KCONFIG_DOT`, then `add_subdirectory(...)` and link `mini_tree`.
2. Edit `board/dts/board.dts` and the SoC `.dtsi`, `board/config/bare.config`, and implement the `hal_*.c` files you need. `board_port.cmake` only needs `mini_tree_register(DTS ...)` — `dtsi/` and `dt-bindings/` next to `board/dts/` are inferred automatically; add `mini_tree_register(LIB ...)` for a kernel or third-party library.
3. `main()` calls `mini_tree_init()` then `mini_tree_start_with_schedule()` (or `mini_tree_start()` plus your own loop).

Follow [porting/en/CHECKLIST.md](porting/en/CHECKLIST.md) for the full bring-up list. The board only provides strong HAL symbols via an OBJECT library — no custom linker script.

### Offline Documentation Portal

All repository documentation, the interactive porting checklist, and the 20-module / 193-function HAL catalog with CH32V307 reference code are bundled into a single portable offline file: **[docs/index.html](docs/index.html)** (zero external dependencies, no machine-specific paths).

- **Open**: Double-click `docs/index.html` (or drag into any browser) on Windows / macOS / Linux.
- **Navigate**: Switch between **中文文档 / HAL 与示例 / 移植清单 / English**; press `/` for instant global search (`Esc` to clear); click **🌐 EN / 中文版** on any bilingual doc to toggle languages; check off items in **移植清单** (saved in browser `localStorage`); switch between 4 built-in themes.
- **Regenerate** after editing or adding any `.md` file or HAL example:

```bash
python3 tools/gen_docs_html.py
```

### Verify

`test/TEST.md` tracks 9 configurations, all passing: bare 931, bare-preempt 885, mini_os 880, FreeRTOS 881, RT-Thread 881, net 962, net-mini_os 911, net-freertos 912, net-rtthread 912 (pass / 0 fail).

`docs/{en,cn}/memory_footprint.md` has measured Flash/RAM across four project sizes (minimal / basic / normal / large) and four optimization levels, built only from in-tree minimal applications.

### Acknowledgments

Thanks to **[RT-Thread](https://github.com/RT-Thread/rt-thread)** for its open-source RTOS ecosystem, BSPs, and reference implementation, which also serves as one of `mini-tree`'s supported OS backends and cross-comparison baselines.

---

<a id="中文"></a>

## 中文

### 它是什么

- **编译期设备树。** `tools/dts/dtc-lite.py` 在 CMake 配置期解析 `.dts`/`.dtsi`，生成 `board_nodes.h`、`board_devtable.h/.c`、`board_probe.c`、`board_handles.h`、`dt_config_gen.h` 和 `dt_used_drivers.txt`。设备查找、probe 表、锁槽位全部编译期确定，运行期零 `strcmp`。
  `status = "disabled"` 的节点沿父链整棵子树裁掉，probe 项、锁槽、驱动源码选择一并移除；`DTC_GEN_COUNT_*` 显式输出（含 `0`），池容量真正归零。
- **静态设备 / 驱动模型。** `struct device` 持有编译期节点、`file_operations`、每设备递归锁、生命周期 I/O 状态和 O(1) `bus_host` 指针。`open`/`init`/`close` 可选——在 `probe()` 内完成初始化的驱动可直接留 `NULL`，成功后自动进入 `DEVICE_STATUS_RUNNING`。`DRIVER_REGISTER_WEAK` 允许板级改驱动名而不改库内 VFS。
- **统一总线生命周期。** `board/src/bus.c` 与 `bus/{spi,i2c,uart,can,i2s}` 共用 host/client 池、父子总线类型校验、指针幂等注册、独占/共享引用计数与临界区保护的异步桥接，对外是强类型 O(1) 的 `struct xxx_bus_client *` 句柄，无虚表开销。
- **可选模块默认全关。** `EVENT_BUS`、`BH_WORK_QUEUE`、`SYSTEM_WDT`、`USB`、lwIP/TLS/HTTP/MQTT、OTA、`SYS_CMD` 在 Kconfig 里默认 n；系统层总开关 `SYSTEM` 默认 y。互斥锁/信号量池默认 0，只在真正需要时实例化（如 `LWIP && !SYS`）。
- **四种 OS 后端。** `core/src/mini_backend_{bare,mini_os,freertos,rtthread}.c`，由 `CONFIG_OS_*` 选择。裸机用 `time_slice/task` 协作式/抢占式调度器；RTOS 后端通过 `mini_tree_start_with_schedule()` 把调度交给内核。
- **薄 HAL + 真实汇编。** `hal_*.c` 全是弱桩，板级在 OBJECT 库里用强符号覆盖。`arch/{arm/cortex-m,riscv,esp,stub}` 提供临界区、WFI 与节拍原语。ESP-IDF 走组件路径（`cmake/esp_idf.cmake`、`Kconfig.projbuild`、`idf_component.yml`）。
- **USB Device（默认关闭）。** 开启 `CONFIG_USB=y` + `CONFIG_USB_TINYUSB=y` 后，内置 TinyUSB 后端经 VFS 提供 CDC-ACM / HID / CDC-ECM-RNDIS-NCM 与默认复合描述符。板级只需实现 `hal_usb.c` 的 4 个硬件钩子，并在 USB ISR 调用 `hal_usb_irq_handler()`；关闭 TinyUSB 时可由原厂栈强覆盖 `hal_usb_*` 协议钩子。
- **统一 Flash 转发。** 一份 `hal_flash` 移植 + DTS 里的 `mt-flash` 分区，经 `mini_log_flash_bind_dev()` / `mini_ota_flash_bind_devs()` 和 `FLASH_CMD_*` ioctl 同时服务 `vfs-flash`、`mini-log`、`mini-ota`。
- **零链接脚本侵入。** `core/include/status.h` 的 `ERR_PTR`/`IS_ERR`/`PTR_ERR` 用编译期 `ERR_BASE`（`(uintptr_t)(-(intptr_t)4096)`）编码，不需要 `error_symbols.ld`。

### 目录结构

| 目录 | 职责 |
| :--- | :--- |
| `arch/` | 架构汇编与节拍源（`arm/cortex-m`、`riscv`、`esp`、`stub`） |
| `core/` | 状态码、临界区、时间、槽位位图、EventBus、后端分发 |
| `hal/` | 弱符号 HAL 契约（`gpio`、`spi`、`i2c`、`uart`、`can`、`i2s`、`usb`、`tim`、`adc`、`dac`、`opa`、`rtc`、`iwdg`、`wwdg`、`flash`、`eth`、`rng`、`crc`、`amp`、`system`） |
| `board/` | device/dev_lifecycle/driver/bus 核心、DTS 片段（`dtsi/`）与 dt-bindings |
| `bus/` | 协议总线层（`spi`、`i2c`、`uart`、`can`、`i2s`） |
| `vfs/` | 设备 VFS 驱动（`file_operations` + `ioctl`） |
| `drivers/` | 外部 IC 驱动（AHT20、W25QXX、ST7789、SHT30 等） |
| `system/` | 两段式启动（`system_init`）、安全停机（`safe_state`）、Flash 转发 |
| `time_slice/` | 裸机协作式 / 抢占式任务调度器（`xtask`） |
| `bh/` | 中断下半部工作队列 |
| `algorithm/` | 缓冲区（SPSC FIFO、双缓冲、环形） |
| `net/` | lwIP 网卡适配（`ethif`、`usbethif`、`pppif`）与 TCP/TLS/HTTP/MQTT 胶水层 |
| `lib/` | 本地可选库（`mini-os`、`mini-ota`、`sys_cmd`） |
| `mini-log/` | 故障 / 控制台 / Flash 环形日志 |
| `cmake/` | 构建模块、交叉工具链与依赖适配 |
| `tools/` | `dts/dtc-lite.py`、`kconfig/`、`gen/`、`deps/`、`gen_docs_html.py` |
| `porting/` | [移植入口](porting/README.md) / [EN](porting/en/README.md)、可复制模板 [template/](porting/template/)、[清单](porting/CHECKLIST.md)、[CH32V307 示例](porting/examples/ch32v307/) |
| `docs/` | [统一离线文档门户](docs/index.html) · [中文导航](docs/cn/SUMMARY.md) / [English](docs/en/SUMMARY.md) |
| `test/` | 集成测试固件与九后端矩阵（[TEST.md](test/TEST.md)） |
| `ide/` | 编辑器桩文件 |

### 三步接入

1. 把 [porting/template/](porting/template/) 复制到工程根目录。设置 `MINI_TREE_DIR`、`MINI_TREE_BOARD_PORT`、`KCONFIG_DOT`，`add_subdirectory(...)` 后链接 `mini_tree`。
2. 改 `board/dts/board.dts` 与芯片 `.dtsi`、`board/config/bare.config`，实现需要的 `hal_*.c`。`board_port.cmake` 只需 `mini_tree_register(DTS ...)`——`board/dts/` 同级的 `dtsi/`、`dt-bindings/` 会自动推断；需要内核或第三方库时再追加 `mini_tree_register(LIB ...)`。
3. `main()` 调用 `mini_tree_init()` 再调 `mini_tree_start_with_schedule()`（或 `mini_tree_start()` + 自写主循环）。

完整移植项见 [porting/CHECKLIST.md](porting/CHECKLIST.md)。板级只需在 OBJECT 库里提供强 HAL 符号，不需要自定义链接脚本。

### 离线统一文档中心

全仓库中英文文档、交互式移植清单以及 20 个 HAL 模块 / 193 函数（含 VFS→DTS 映射表与 CH32V307 参考源码）已整合为单文件可移植门户：**[docs/index.html](docs/index.html)**（零外部依赖，无本机路径）。

- **打开方式**：在任意电脑（Windows / macOS / Linux）直接双击 `docs/index.html` 或拖进浏览器即可离线查阅。
- **常用操作**：顶部/左侧切换 **中文文档 / HAL 与示例 / 移植清单 / English**；按 `/` 全局实时搜索（`Esc` 清空）；中英文双语文档右上角点 **🌐 EN 英文版 / 中文版** 一键互切；**移植清单** 支持勾选并本地持久化；右上角支持 4 套主题切换。
- **更新生成**：修改或新增任意 `.md` 文档或 HAL 示例后，在仓库根目录运行后刷新浏览器即可：

```bash
python3 tools/gen_docs_html.py
```

### 验证状态

`test/TEST.md` 记录九套配置，全部通过：bare 931、bare-preempt 885、mini_os 880、FreeRTOS 881、RT-Thread 881、net 962、net-mini_os 911、net-freertos 912、net-rtthread 912（pass / 0 fail）。

`docs/{cn,en}/memory_footprint.md` 是按最小 / 基础 / 正常 / 大项目四阶段、四档优化等级实测的 Flash/RAM 数据，来源仅为本仓自建的最小应用。

### 致谢

感谢 **[RT-Thread](https://github.com/RT-Thread/rt-thread)** 开源实时操作系统生态及完善的多平台 BSP / 驱动参考实现，同时也是 `mini-tree` 支持的 OS 后端与横向对比基准之一。
