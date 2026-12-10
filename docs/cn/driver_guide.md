# 设备树与驱动

> DTS 布局、dtc-lite 流水线、`DRIVER_REGISTER`、compatible 与属性契约。

| 项 | 内容 |
| :--- | :--- |
| **读者** | 写平台 dtsi / 写 VFS 驱动的人 |
| **前置** | [getting_started.md](getting_started.md) · [device_tree_porting.md](device_tree_porting.md) |
| **相关** | [tools_guide.md](../tools_guide.md) · [architecture.md](architecture.md) |

---

## 目录

- [设备树与驱动](#设备树与驱动)
  - [目录](#目录)
  - [1. 文件布局](#1-文件布局)
    - [中间件（本仓库）](#中间件本仓库)
    - [平台工程（推荐）](#平台工程推荐)
  - [2. dtc-lite 流水线](#2-dtc-lite-流水线)
  - [3. DRIVER_REGISTER](#3-driver_register)
  - [4. 当前仓库已注册驱动（扫描结果）](#4-当前仓库已注册驱动扫描结果)
  - [5. compatible 与属性](#5-compatible-与属性)
    - [5.1 命名习惯](#51-命名习惯)
    - [5.2 属性直投](#52-属性直投)
    - [5.3 status / criticality / deps](#53-status-criticality-deps)
  - [6. 运行期 API](#6-运行期-api)
  - [7. Remove 生命周期](#7-remove-生命周期)
  - [相关文档](#相关文档)

---

## 1. 文件布局

### 中间件（本仓库）

| 路径 | 说明 |
| :--- | :--- |
| `board/dts/board.dts` | **占位**根节点（仅 `mini-tree,placeholder`，无外设）；板级用 `mini_tree_register(DTS ...)` 覆盖 |
| `board/dtsi/` | **节点模板库**：`example-soc.dtsi` + `vfs/` + `drivers/` 模板；参数全 0 占位，板级拷走填值；`mini_tree_register(DTSI ...)` 可指向平台自有 dtsi |
| `board/dt-bindings/{gpio,spi,uart,tim}/` | 通用 `#define`，供 dtsi `#include <dt-bindings/...>` |
| `drivers/<chip>/{include,src}` | 产品驱动（39 个）；CMake / `dtc-lite` GLOB 扫描 |

> **模板用法**：drivers 模板挂载在 vfs 模板定义的 label 上（如 `&i2c0 { aht20: aht20@0 {...} }`）。板级同时启用总线节点与器件节点（`status = "okay"`）；实例池大小自动 = `DTC_GEN_COUNT_*`（同名 compatible 节点数，缺省 1），无需手调。

### 平台工程（推荐）

```text
# ESP 参考：components/board_esp32s3/
dts/board.dts                      # DTS 注册入口
dtsi/<soc>.dtsi                    # SoC / 总线 / 产品片段
dtsi/<soc>-product-drivers.dtsi
…
# HAL 强符号：components/hal_esp32s3/
```

> 上例：`DTS` 注册入口、SoC/产品 dtsi 片段、HAL 强符号与例外驱动均位于平台工程。

CMake：`mini_tree_register` 的 `DTS` / `DTSI`；厂商头搜索：`VENDOR_INC_DIRS` / `VENDOR_DEFINES`。

产品驱动与 ESP 接线见 [getting_started.md](getting_started.md) §4.2。

---

## 2. dtc-lite 流水线

```bash
python3 tools/dts/dtc-lite.py <board.dts> <out_dir> \
  vfs/spi vfs/uart … drivers/w25qxx … \
  -I <vendor_include_dir> … -D <NAME[=VALUE]> …
```

> 上例：`<board.dts>` 为入口，`<out_dir>` 为生成目录，其后为 `DRIVER_REGISTER` 扫描目录列表；`-I` 追加厂商头搜索目录、`-D` 追加预处理宏（对应根 `CMakeLists.txt` 的 `VENDOR_INC_DIRS` / `VENDOR_DEFINES`）。

根 `CMakeLists.txt` 已传入本仓库相关 vfs/bus/drivers 目录。

| 步骤 | 行为 |
| :--- | :--- |
| 预处理 | 处理 `#include`，可对厂商头做 cpp |
| 解析 | 手写词法 + 递归下降 → AST |
| 合并 | `/ { }`、`&label { }` overlay |
| 扫驱动 | 在给定源目录找 `DRIVER_REGISTER` |
| 生成 | 见下表 |

| 生成文件 | 内容 |
| :--- | :--- |
| `board_nodes.h` | `device_id_t`、`DEV_ID_*`、`DEV_ID_COUNT`、chosen 宏 |
| `board_devtable.h/.c` | `board_node_get` / `board_dev_find*` / cascade 等 |
| `board_probe.c` | probe/remove 函数表与顺序 |
| `dt_config_gen.h` | `DTC_GEN_COUNT_*`、时钟/容量聚合 |
| `board_handles.h` | chosen 句柄类宏 |

---

## 3. DRIVER_REGISTER

定义于 `board/include/driver.h`：

```c
DRIVER_REGISTER(name, "compatible-string", probe_fn, remove_fn);
```

展开为：

- `int board_driver_probe_<name>(struct device *dev);`
- `int board_driver_remove_<name>(struct device *dev);`

dtc-lite 把它们收进静态表；**运行期不再 `strcmp` 匹配驱动名**（compatible 在生成期已绑定）。

规则：

- `name`：C 标识符，全局唯一
- `compatible`：与 DTS 节点 `compatible = "..."` **完全一致**
- `probe`/`remove`：返回 `MINI_OK` 或 `MINI_ERR_*`

### 3.1 MINI_MAGIC_REGISTER（ioctl 命令基址）

模块头用注册宏声明自己的 ioctl 命令基址，不再维护集中表：

```c
#define SPI_CMD_BASE MINI_MAGIC_REGISTER(SPI)
#define SPI_CMD_TRANSFER (SPI_CMD_BASE + 0x01)
```

- `MINI_MAGIC_REGISTER(NAME)`：组内号从 0 向上自动分配；
- `MINI_MAGIC_REGISTER(NAME, GROUP)`：显式指定组内号（占魔数低字节）；
- 宏展开为 `MINI_IOTCAL_MAGIC_<NAME>`；真实数值在 CMake configure 期由 `tools/gen/gen_magic_defs.py` 按注册点文件路径（ASCII 折叠，占高位）+ 组内号（低字节）生成，冲突自动消解，并以 `-DMINI_IOTCAL_MAGIC_<NAME>=<value>` 注入，不需要生成头文件；
- 外部工程在 `add_subdirectory(mini_tree)` **之前**用同一个函数注册设备树与扫描目录：

```cmake
include(${MINI_TREE_DIR}/cmake/mini_tree.cmake)
mini_tree_register(
    DTS     ${CMAKE_CURRENT_SOURCE_DIR}/board.dts     # 入口 dts（可多个）
    DTSI    ${CMAKE_CURRENT_SOURCE_DIR}/dtsi          # 外部 dtsi 文件或目录
    DRIVERS ${CMAKE_CURRENT_SOURCE_DIR}/my_vfs        # vfs 与产品驱动合并扫描
            ${CMAKE_CURRENT_SOURCE_DIR}/my_drivers)
```

- `DTS` 第一个文件作为入口，其余仅作为依赖；`DTSI` 接受文件或目录（目录展开为 `*.dtsi`），都可以在仓库外。
- `DRIVERS` 不区分 vfs 与产品驱动，两者使用同一套 `DRIVER_REGISTER` / `MINI_MAGIC_REGISTER` 扫描。

命名全小写 `snake_case`，**不加 `s_`/`g_`/`k_` 前缀**（Linux 内核命名，`.clang-tidy` 的 `readability-identifier-naming` 强制，函数以模块名作前缀）：`x_task` / `list_node` / `struct event` 等；文件作用域静态对象直接起名（`client_pool_ctrl`）。代码风格即 **Linux 内核风**（Tab=8 缩进、100 列、函数大括号换行、指针靠右），见 [coding_style.md](coding_style.md)。app 层为建议，app 以下为强规定。

---

## 4. 当前仓库已注册驱动（扫描结果）

| 区域 | 示例 compatible / 注册名 |
| :--- | :--- |
| `vfs/spi` | `mt-spi-master` / `mt-spi-slave` / `mt-spi-{master,slave}-client` |
| `vfs/uart` | `mt-uart` / `mt-uart-client` |
| `vfs/i2c` · `vfs/i2s` | `mt-i2c-{master,slave}` / `mt-i2s-{master,slave}` + `*-client` |
| `vfs/can` | `mt-can-host` / `mt-can-client` |
| `vfs/usb` | `mt-usb-otg-host` / `mt-usb-cdc-acm` / `mt-usb-cdc-ecm` / `mt-usb-hid` |
| `vfs/gpio` · `adc` · `dac` · `tim` · `rtc` · `iwdg` · `wwdg` | `mt-gpios` / `mt-adc` / `mt-dac` / `mt-tim` / `mt-rtc` / `mt-iwdg` / `mt-wwdg` |
| `drivers/<chip>/` | 产品驱动 39 个（GLOB 扫描）；例：`winbond,w25qxx`、`sitronix,st7789`、`solomon,ssd1306`、`modbus,rtu-rs485` … |
| `board` | `board,safety-hw` |

产品驱动目录约定：`drivers/<chip>/{include,src}`。CMake / dtc-lite 同时扫描 `drivers/*/include` 与 `drivers/*/src`，**勿**再维护逐文件列表。

以源码中 `DRIVER_REGISTER` 行为准；增删驱动后需重跑 dtc-lite。

**ioctl / 读写语义汇总**见 [peripherals.md](peripherals.md)。

ESP 接线细节见 [getting_started.md](getting_started.md) §4.2。

---

## 5. compatible 与属性

### 5.1 命名习惯

所有驱动注册的 compatible 统一为 `mt-<外设或驱动名>` (不带厂商前缀):

| 角色 | 风格 | 例 |
| :--- | :--- | :--- |
| 控制器 host | `mt-<外设名>` / `mt-*-master` / `mt-*-host` | `mt-spi-master`、`mt-can-host`、`mt-usb-otg-host` |
| 总线客户端 | `mt-<…>-client` | `mt-spi-master-client` |
| 产品驱动 | `mt-<芯片/型号名>` | `mt-ads1115`、`mt-mpu6050` |
| 板级特殊 | `mt-board-…` | `mt-board-safety-hw` |

### 5.2 属性直投

常见键（外设而异）：`reg`、`interrupts`、`status`、`*-base`、`*-clk`、`tx-port`/`rx-pin`/`*-af`、`prescaler`、`dma-*`、`irqn`、`irq-priority`、`it-enable` …

值应为 **展开后的整数**（厂商宏），由 VFS probe 填进 `hal_*_config` / `hal_*_bus_config`。

### 5.3 status / criticality / deps

- `status = "okay"/"disabled"`（生成进节点默认状态）
- criticality：probe 失败时 IGNORE / WARNING / FATAL（见 `device.h`）
- `deps`：依赖其它 `device_id_t`，probe 前检查

---

## 6. 运行期 API

| API | 用途 |
| :--- | :--- |
| `device_find` / `_by_label` / `_by_compatible` / `_by_id` | 查找 |
| `device_get_prop_int` / `_str` / `_bool` / `_int_array` | 读属性 |
| `device_get_reg` / `device_get_irq` | 读 reg/irq 表 |
| `device_open` / `read` / `write` / `ioctl` / `close` | 持锁 I/O |
| `board_dev_get` / `board_probe_order` | 表访问（生成头） |

---

## 7. Remove 生命周期

带 fops 的驱动建议顺序（`driver.h` 注释）：

1. `dev_lc_remove_start(device_lc(dev))`
2. `device_ops_unregister(dev)`
3. `dev_lc_remove_drain(..., MINI_WAIT_FOREVER)`
4. 释放硬件 / bus
5. `dev_lc_remove_finish(...)`

Probe 成功路径：`drivers/` 目录产品驱动无需手动调用 `device_lc_bind(dev)`（框架 `device_tree_init` 已统一绑定）；VFS 层驱动（`vfs/`）因池重置需显式再绑定。

---

## 相关文档

- [usb_tusb_port.md](usb_tusb_port.md) · [peripherals.md](peripherals.md) · [amp.md](amp.md)
- [tools_guide.md](../tools_guide.md)
- [service_spec.md](service_spec.md) · [faq.md](faq.md)
