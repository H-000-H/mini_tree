# 文件索引

> 中间件源码导航（不含 `lib/**` 积木树）。路径相对仓库根。可选积木可能仅在 Fetch 缓存中，见 [ecosystem.md](ecosystem.md)。

| 项 | 内容 |
| :--- | :--- |
| **读者** | 找文件 / Code Review |
| **相关** | [architecture.md](architecture.md) · [design_decisions.md](design_decisions.md) |

---

## 顶层

| 路径 | 说明 |
| :--- | :--- |
| `CMakeLists.txt` | 静态库 `mini_tree`、genconfig、dtc-lite、魔数生成、源文件集合 |
| `Kconfig.mini_tree` | 公开配置树（入库） |
| `Kconfig.non_esp` / `Kconfig.projbuild` | 非 ESP / ESP-IDF 入口（各自 source `Kconfig.mini_tree`） |
| `.config` | 功能裁剪点文件 |
| `compile_flags.txt` / `.clangd` | clangd 编译数据库 |
| `.clang-format` · `.clang-format-ignore` · 分层 `.clang-tidy` | 代码风格：格式化 + 命名规范；app 层建议、app 以下强规定 |
| `porting/` | 统一板级移植入口、模板（`template/`）与移植清单（`CHECKLIST.md`） |
| `LICENSE` / `NOTICE` | Apache-2.0 全文 / 第三方归属 |
| `.gitignore` | 构建产物与本地 IDE 噪声（对齐平台仓） |
| `README.md` / `CHANGELOG.md` / `CONTRIBUTING.md` | 入口、变更、贡献（开源惯例留根目录） |
| `docs/` | 全部专题文档（见 [README.md](README.md)） |

> 构建为通用 CMake：HAL 提供 weak 空实现，板级通过 `mini_tree_register(DTS ...)` / `MINI_TREE_BOARD_PORT` 注入设备树，`mini_tree_register(LIB ...)` 注册外部库。ESP-IDF 组件路径见 [getting_started.md](getting_started.md) §4.2。

---

## board/（设备模型与设备树）

| 路径 | 说明 |
| :--- | :--- |
| `include/device.h` | 设备模型、属性、持锁 VFS 包装 |
| `include/driver.h` | `DRIVER_REGISTER`、`board_driver_probe_all` |
| `include/bus.h` | 统一总线生命周期/池/异步桥接（`bus.c`） |
| `include/dev_lifecycle.h` | 驱动 I/O 生命周期 |
| `include/board_config.h` | 容量宏聚合、`dt_config_gen` / `config.h` |
| `src/board_device.c` | 设备实例与查找 |
| `src/board_driver.c` | probe 调度、safety-hw 注册 |
| `src/bus.c` | 控制器表 |
| `src/dev_lifecycle.c` | lifecycle 实现 |
| `dts/board.dts` | **占位** DTS（仅 `compatible = "mini-tree,placeholder"`）；板级用 `mini_tree_register(DTS ...)` 覆盖 |
| `dtsi/example-soc.dtsi` | 通用示例（cpus/soc/gpio/uart 模板）；平台用 `mini_tree_register(DTSI ...)` 覆盖 |
| `dt-bindings/` | gpio/spi/uart/tim 参数宏（中间件通用） |

---

## hal / vfs / bus

外设矩阵见 [architecture.md §2.1](architecture.md#21-外设覆盖当前)。

命名约定：

- HAL：`hal/<name>/hal_<name>.{h,c}`
- VFS：`vfs/<name>/vfs-<name>.{c,h}`
- Bus：`bus/<name>/<name>_bus.{c,h}`

另：`hal/amp`、`hal/rng`、`hal/crc`、`hal/opa`、`hal/eth`、`hal/system`、`hal/paths.cmake`。

---

## core / interrupt / system

| 路径 | 说明 |
| :--- | :--- |
| `core/include/status.h` | `MINI_ERR_*`、`ERR_PTR` |
| `core/include/compiler_compat.h` | 可移植属性与 mem API |
| `core/include/event_bus.h` | 事件总线 |
| `core/include/system_log.h` | 日志 |
| `core/src/*.c` | 上述实现 |
| `core/include/mini_backend.h` | 内部可移植层总头（非对外 API） |
| `core/src/mini_backend_{bare,mini_os,freertos,rtthread}.c` | 四后端 |
| `bh/work_queue.{c,h}` | 下半部工作队列（可选，`CONFIG_BH_WORK_QUEUE`） |
| `system/` | init、safe_state、`flash_bridge`（log/ota 走 `vfs-flash` ioctl 转发，纯 C） |
| `lib/sys_cmd/` | 独立 C++ 命令分发小库子模块（`CONFIG_SYS_CMD`，默认关） |
| `time_slice/task/xtask*.{c,h}` | 裸机调度（协调式 `xtask_coop.c` / 抢占式 `xtask_preempt.c` / 共用 `xtask.h`） |

---

## tools / ide / 其它

| 路径 | 说明 |
| :--- | :--- |
| `tools/dts/dtc-lite.py` · `tools/dts/dtc_lite/` | 设备树编译器包 |
| `tools/kconfig/genconfig.py` | Kconfig → `config.h` |
| `tools/gen/gen_magic_defs.py` | 扫描 `MINI_MAGIC_REGISTER` → `-DMINI_IOTCAL_MAGIC_*` |
| `ide/stubs/` | clangd 生成头占位 |
| `drivers/<chip>/` | 产品驱动共 **39 个**（`include/` + `src/`，`DRIVER_REGISTER` + dtc-lite 编译期 probe）；例 `w25qxx`、`st7789`、`ssd1306`…；**无**旧 `drivers/flash` |
| `vfs/can/vfs-can.{c,h}` | CAN VFS（`can_hook` 调用点；声明与弱实现在 `hal/can/hal_can.{h,c}`，见 [can_hook.md](can_hook.md)） |
| `algorithm/buffer/` | 环形/双缓冲 |
| `cmake/*.cmake` | `mini_tree`（注册/codegen）、`dep_fetch`（本地路径解析）、`freertos` / `rtthread`、net/USB 内部适配、`esp_idf` |

---

## net/（网络协议栈胶水）

| 路径 | 说明 |
| :--- | :--- |
| `port/ethif/ethif.{c,h}` | 片内以太网 lwIP netif 适配（`net -> vfs/eth -> hal_eth`） |
| `port/pppif/pppif.{c,h}` | PPP 网卡 lwIP netif 适配 |
| `port/usb/usbethif.{c,h}` | TinyUSB CDC-NCM/RNDIS 网卡 lwIP netif 适配 |
| `port/tcp/tcp_client.{c,h}` · `tcp_server.{c,h}` | TCP 客户端/服务端 |
| `port/tls/tls_client.{c,h}` | mbedTLS `altcp_tls` 通道（优先接 `hal_rng_read`） |
| `port/http/` · `port/https/` | coreHTTP v3 明文/加密客户端 |
| `port/mqtt/` · `port/mqtts/` · `port/mqtt_broker/` | coreMQTT v5 客户端/MQTTS/轻量 Broker |
| `port/transport_glue/transport_glue.{c,h}` | `network_transport_*` 适配层 |
| `port/net_error.h` | `NET_OK` / `NET_ERR_*` 错误码体系 |

---

## UI 库胶水层（已移出本仓）

> `ui/` 不在 mini_tree 里，按分层原则落在**工程顶层**（`<project>/ui/`）：
> `ui/display/display_ui_bridge.h` 统一桥接头 + `ui/lvgl/` 等具体 port，
> 只经 `device_ioctl(DISPLAY_CMD_*)` 触显示硬件，零第三方库依赖。
> 其它库由板级 `mini_tree_register(LIB ...)` 注册；中间件不感知 UI 层的存在。

> `lib/` 现状：包含 **mini-os**、**mini-ota**、**sys_cmd** 等子模块（`coreHTTP`/`coreMQTT` 按需接入）；FreeRTOS、RT-Thread、TinyUSB、lwIP 及其它库全部由板级 `mini_tree_register(LIB ...)` 注册本地路径。

---

## 列出全部源文件

```bash
find . -type f \( -name '*.c' -o -name '*.h' -o -name '*.cpp' -o -name '*.hpp' \) \
  ! -path './lib/*' ! -path './build/*' | sort
```

以上命令列出中间件源码（不含积木与构建产物）。

---

## 相关文档

- [architecture.md](architecture.md) · [driver_guide.md](driver_guide.md) · [ecosystem.md](ecosystem.md)
