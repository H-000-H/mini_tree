# 设备树移植手册（集中版）

> 启动代码请用 `mini_tree_init()` → 建对象 → `mini_tree_start()`；本文的分步流程是其内部实现，完整示例见 [getting_started.md §6.1](getting_started.md#61-csystem_inith)。

> 把 mini_tree 中间件接到新 SoC / 新板级时，**设备树（DTS/DTSI）相关的全部步骤都收在这篇**，不再分散到 architecture / porting_guide / getting_started 各处。HAL 后端、OS 后端、CMake 总流程见文末"相关文档"。
>
> 本文所有示例均对照当前仓库真实机制（`tools/dts/dtc-lite.py`、`board/dtsi/*`、`drivers/bmp280` 等）与当前 API 编写。

| 项 | 内容 |
| :--- | :--- |
| **读者** | 接新平台 / 新板级、写产品驱动的工程师 |
| **前置** | 了解 Linux 设备树基本概念（`compatible` / `reg` / `status` / `&label` 覆盖） |
| **相关** | [driver_guide.md](driver_guide.md)（驱动编写）· [architecture.md](architecture.md)（分层与启动）· [getting_started.md](getting_started.md)（构建）|

---

## 1. 为什么用设备树，以及它在这里怎么工作

mini_tree 走 **Linux 式设备树**，但**不依赖内核 dtc**：自研 `tools/dts/dtc-lite.py`（手写词法 + 递归下降解析器）在**编译期**把 `*.dts` / `*.dtsi` 解析成普通 C 静态表（`board_nodes.h`、`dt_config_gen.h`、`board_devtable.c`、`board_probe.c`）。

关键区别（与 Zephyr 等）：

- 生成物是**普通 C 静态表**，可直接断点、看符号、grep，调试友好。
- 驱动匹配是**编译期**收录（`DRIVER_REGISTER` 宏 + dtc-lite 扫描），运行时**无 `strcmp` 匹配**、无动态注册表。
- 池大小、主机数量等由**节点数自动生成**（`DTC_GEN_COUNT_*` 宏），不手填魔法数字。

---

## 2. dtc-lite 编译流水线

```
board/dts/board.dts                ← 板级入口 (/dts-v1/; includes; / { } ; &label 覆盖)
        │
        │  ① C 预处理器（#include / #define / #ifdef，系统 cpp；dt-bindings 常量在此展开）
        ▼
        │  ② 递归下降解析 → AST（节点树、属性、&label 引用解析）
        ▼
        │  ③ Transformer 生成：
        ▼
   <build>/generated/board/mini_tree/
        ├── board_nodes.h       设备 ID 枚举 (device_id_t) + 节点结构声明
        ├── dt_config_gen.h     DTC_GEN_COUNT_* / DTC_GEN_*_HZ / 主机 MAX 等常量
        ├── board_devtable.c    设备表（name / compatible / label / 属性）
        └── board_probe.c       按 DRIVER_REGISTER 生成的 probe/remove 函数表
```

CLI（通常 CMake 自动调用，无需手跑）：

```bash
python3 tools/dts/dtc-lite.py board/dts/board.dts <build>/generated <driver_dirs...>
```

`driver_dirs` 是各驱动 `.c` 所在目录，dtc-lite 扫描其中的 `DRIVER_REGISTER(...)` 宏来生成 probe 表。

---

## 3. 三种文件放置位置

| 位置 | 路径 | 说明 |
| :--- | :--- | :--- |
| 中间件占位（本仓） | `board/dts/board.dts`、`board/dtsi/example-soc.dtsi`、`board/dtsi/drivers/*.dtsi`、`board/dtsi/vfs/*.dtsi` | 通用模板，无真实外设；`board.dts` 无节点也能走通流水线 |
| 平台工程（正式） | 由 `mini_tree_register(DTS/DTSI ...)` / `MINI_TREE_BOARD_PORT` 指向 | **真实 SoC / 板级文件放这里**，覆盖中间件占位 |
| dt-bindings 常量 | `board/dt-bindings/<bus>/*.h` | `#include <dt-bindings/...>` 的宏定义（如 `DTS_GPIO_DEFAULT_INTR`） |

> **核心约定**：中间件本仓只保留占位示例；正式板级文件放平台工程，通过 CMake 变量覆盖。不要往本仓 `board/dtsi/` 塞厂商专用 dtsi（用 `VENDOR_INC_DIRS` 引入厂商宏）。

> **⚠ 静默坑 1：`-I` 搜索路径只用来提宏，不能用来引入节点。** 凡是通过 `-I`（含 `VENDOR_INC_DIRS`）加入搜索路径的头文件，dtc-lite 走 `cpp -dM` **只提取 `#define` / enum 常量**，文件内容里的 DTS 节点会被整段忽略且不报错（判定见 `compiler.py` 的 `_is_extra_header()`）。因此**不要**把 `.dtsi` 放进 `-I` 目录再用 `#include` 引——那不会把节点带进来，只会提走它里面的宏。SoC / 设备节点要么**直接内联进 `board.dts`**，要么放在非 `-I` 的 `DTSI` 目录用 `/include/` 引入。典型表象：`DEV_ID_COUNT == 1`（只剩根节点），构建却 0 error。详见 §11。

---

## 4. 节点模板写法（DTSI）

### 4.1 SoC 骨架模板

`board/dtsi/example-soc.dtsi` 给出标准骨架：`cpus` / `soc`（带 `compatible = "simple-bus"`、`ranges`）/ `gpio` / `uart`。平台把它复制为 `<soc>.dtsi`，把数值换成厂商宏，再用 `mini_tree_register(DTSI ...)` 指向。

```dts
// 平台工程 my_soc.dtsi（从 example-soc.dtsi 复制改名）
/include/ "dt-bindings/gpio/gpio-parameter.h"

/ {
    compatible = "vendor,my-soc";
    #address-cells = <1>;
    #size-cells = <0>;

    soc: soc {
        compatible = "simple-bus";
        ranges;
        #address-cells = <1>;
        #size-cells = <0>;

        gpio: gpio@0 {
            compatible = "mt-gpios";
            reg = <0>;
            gpio-controller;
            #gpio-cells = <2>;
            status = "disabled";   // 板级 &gpio { status = "okay"; } 打开
        };

        i2c0: i2c@1 {
            compatible = "mt-i2c-master";
            reg = <1>;
            #address-cells = <1>;
            #size-cells = <0>;
            i2c-clk = <400000>;   // 总线时钟，板级可改
            status = "disabled";
        };
    };
};
```

### 4.2 产品驱动节点模板

每个产品驱动一个 `board/dtsi/drivers/<chip>.dtsi`，用 `&i2c0 { }` 形式挂到总线，**所有数值 0 占位 + `status = "disabled"`**，板级再打开。池大小自动 = `DTC_GEN_COUNT_<COMPAT_UPPER>`（启用节点数；无启用节点/节点被禁用时生成器显式输出 `0`，覆盖板级缺省 1）。

```dts
// board/dtsi/drivers/bmp280.dtsi（本仓现有模板，照抄即可）
&i2c0 {
bmp280: bmp280@0 {
    compatible = "mt-bmp280";
    reg = <0>;          // I2C 7bit 地址，典型 0x76/0x77
    status = "disabled";
};
};
```

### 4.3 `status` 约定

- `status = "okay"`：设备参与编译与 probe。
- `status = "disabled"`（含 `reserved` / `fail*`，且沿父链继承）：dtc-lite **在生成期直接裁剪**该节点及其子树——不进入 `DEV_ID_*` / `DEV_ID_COUNT`、设备表、probe 表、锁槽位、`DTC_GEN_COUNT_*`（显式输出 `0` 覆盖板级缺省值 1），对应驱动源码也不进入 `dt_used_drivers.txt` 编译集。
- 板级通过 `&label { status = "okay"; ...覆盖属性... };` 打开并填真实值。

> **⚠ 覆盖的前提：`label` 必须已在某个 dtsi 里声明过（`label: node@x { }`）**。若 `&label` 引用的标签不存在，dtc-lite **不会报错**，而是自动"虚空创生"一个 `/soc/<label>` 孤儿节点，把 `status` / 覆盖属性挂到它上面——真正的目标节点完全没被改动，导致 `DEV_ID_*` 仍是 `disabled`、属性（如 `clock-frequency`）也没覆盖进去。真实案例：`board.dts` 用 `&cpu0`，但 `cpu.dtsi` 里写的是 `cpu@0`（无 `cpu0:` 标签），结果 `/cpus/cpu@0` 保持 `disabled`，`status="okay"` 和 `clock-frequency=<72MHz>` 全部落到虚空节点。修复：给节点加标签 `cpu0: cpu@0 { ... }`，引用即命中。

---

## 5. 写板级 DTS（完整示例）

板级 `board.dts` 是入口，负责 include SoC dtsi + 打开/覆盖节点：

```dts
// 平台工程 boards/my_board/board.dts
/dts-v1/;

/include/ "my_soc.dtsi"          // 平台 SoC 骨架（DTSI 注册指向 boards/my_board/dtsi/）
/include/ "bmp280.dtsi"          // 产品驱动模板（中间件 board/dtsi/drivers/，或平台自带）

/ {
    compatible = "vendor,my-board";
    #address-cells = <1>;
    #size-cells = <0>;
};

/* 打开 GPIO 控制器，填真实基地址 */
&gpio {
    status = "okay";
    reg = <0x40021000>;
};

/* 打开 I2C0，挂 BMP280（真实 7bit 地址 0x76） */
&i2c0 {
    status = "okay";
    i2c-clk = <400000>;

    bmp280@76 {
        compatible = "mt-bmp280";
        reg = <0x76>;
        status = "okay";
    };
};
```

> 注意：板级 dts 里只要 `&i2c0` 已在本板定义（来自 `my_soc.dtsi`），`bmp280.dtsi` 里的 `&i2c0 { ... }` 会与板级合并——**模板里的 `status="disabled"` 会被板级 `status="okay"` 覆盖**。若板级已自带 bmp280 节点，则无需再 include 模板。

---

## 6. dtc-lite 生成物详解

### 6.1 `board_nodes.h` —— 设备 ID 枚举

每个 `status="okay"` 的节点（含 `chosen` 等）得到一个 `DEV_ID_<label>` 枚举值，业务/驱动用它索引设备，**不靠字符串查找**：

```c
typedef enum {
    DEV_ID_ = 0,
    DEV_ID_gpio = 1,
    DEV_ID_i2c0 = 2,
    DEV_ID_bmp280 = 3,
    DEV_ID_COUNT = 4
} device_id_t;
```

### 6.2 `dt_config_gen.h` —— 计数与主机常量

节点数 → `DTC_GEN_COUNT_<COMPAT_UPPER>`；还有时钟、tick、主机数量等：

```c
#define DTC_GEN_COUNT_MT_BMP280  1     // bmp280 节点数 → 驱动静态池大小
#define DTC_GEN_COUNT_MT_I2C_MASTER    1
#define DTC_GEN_CPU_CLOCK_HZ        168000000
#define DTC_GEN_TICK_RATE_HZ        1000
#define DTC_GEN_I2C_HOST_MAX        3
```

驱动用它定义静态池（见 §8），**节点增删自动调整池大小，无需手改**。

### 6.3 `board_devtable.c` / `board_probe.c`

- `board_devtable.c`：设备表，含 name / compatible / label / 解析后的属性（int / str / bool / reg / irq）。
- `board_probe.c`：dtc-lite 扫描所有 `DRIVER_REGISTER` 宏生成的 `board_driver_probe_<name>()` 函数表；`board_driver_probe_all()` 遍历设备、按 compatible 匹配驱动、调 probe。

---

## 7. 驱动如何对接 DTS

### 7.1 注册驱动

`DRIVER_REGISTER(name, compat, probe_fn, remove_fn)` —— `compat` 必须与 dtsi 节点的 `compatible` **完全一致**（逗号分隔的字符串）：

```c
// drivers/bmp280/src/bmp280_drv.c
#include "driver.h"
#include "device.h"
#include "dt_config_gen.h"

static int bmp280_probe(struct device* pdev)
{
    /* 见 §8 完整示例 */
}

static int bmp280_remove(struct device* pdev)
{
    /* dev_lifecycle 标准 remove 序列，见 driver.h 注释 */
}

DRIVER_REGISTER(bmp280, "mt-bmp280", bmp280_probe, bmp280_remove);
```

> 运行时**无 strcmp 匹配**：dtc-lite 在编译期把 `DRIVER_REGISTER` 收进 `board_probe.c`，`board_driver_probe_all()` 直接按表调用。改了 compatible 必须重跑 dtc-lite（CMake 自动）。

### 7.2 在 probe 里取属性

`device_get_prop_int / _str / _bool / _int_array`、`device_get_reg / _irq` 全部从编译期表读取：

```c
int reg_addr = device_get_prop_int(pdev, "reg", -1);          // I2C 地址
int clk      = device_get_prop_int(pdev, "i2c-clk", 400000);   // 总线时钟
const char* name = device_get_name(pdev);                     // 节点 label/name
```

### 7.3 取依赖设备（如 I2C 总线）

设备节点若通过 `&i2c0` 挂载，驱动用 `device_get_phandle_dev` 或 `board_dev_get(DEV_ID_i2c0)` 拿到总线设备：

```c
struct device* bus = board_dev_get(DEV_ID_i2c0);   // 编译期枚举，零查找
if (IS_ERR_OR_NULL(bus))
    return PTR_ERR(bus);
```

---

## 8. 完整移植示例（可编译代码）

下面给出一个**自包含的传感器驱动 + 板级 dts + CMake 注入**最小闭环，照抄即可跑通流水线。

### 8.1 驱动：`drivers/bmp280/src/bmp280_drv.c`（节选，真实写法风格）

```c
/* SPDX-License-Identifier: Apache-2.0 */
#include "bmp280_drv.h"
#include "bmp280_regs.h"
#include "compiler_compat.h"
#include "device.h"
#include "driver.h"
#include "dt_config_gen.h"
#include "mini_backend.h"
#include "status.h"
#include "system_log.h"
#include "vfs-i2c.h"
#include <stddef.h>
#include <stdint.h>

/* 池大小由 DTS 节点数自动生成：板级每多一个 bmp280 节点，池自动增大 */
#define BMP280_POOL_COUNT  DTC_GEN_COUNT_MT_BMP280

struct bmp280_device {
    struct device* bus;       /* I2C 总线设备 */
    int            addr;      /* 7bit 地址 */
    /* ... 校准系数、状态 ... */
};

/* 静态池：编译期固定大小，无运行时堆分配 */
static struct bmp280_device bmp280_pool[BMP280_POOL_COUNT] MINI_ALIGNED(4);
static uint8_t bmp280_used[BMP280_POOL_COUNT] MINI_ALIGNED(4);

static struct bmp280_device* bmp280_claim(void)
{
    for (int i = 0; i < BMP280_POOL_COUNT; i++)
    {
        if (!bmp280_used[i])
        {
            bmp280_used[i] = 1u;
            return &bmp280_pool[i];
        }
    }
    return NULL;
}

static int bmp280_probe(struct device* pdev)
{
    struct bmp280_device* dev = bmp280_claim();
    if (dev == NULL)
        return MINI_ERR_NOMEM;

    /* 1. 取板级属性（reg = I2C 地址） */
    dev->addr = device_get_prop_int(pdev, "reg", -1);
    if (dev->addr < 0)
        return MINI_ERR_INVAL;

    /* 2. 取总线依赖（编译期枚举，零查找） */
    dev->bus = board_dev_get(DEV_ID_i2c0);
    if (IS_ERR_OR_NULL(dev->bus))
        return PTR_ERR(dev->bus);

    /* 3. 绑定生命周期（probe 阶段才可注册，见 driver.h） */
    /* device_lc_bind(pdev); */

    MT_LOG_INFO("bmp280", "probed @0x%02x on i2c0", dev->addr);
    return MINI_OK;
}

static int bmp280_remove(struct device* pdev)
{
    /* dev_lc_remove_start / device_ops_unregister / dev_lc_remove_drain /
       dev_lc_remove_finish 标准序列见 driver.h 注释 */
    return MINI_OK;
}

DRIVER_REGISTER(bmp280, "mt-bmp280", bmp280_probe, bmp280_remove);
```

### 8.2 板级 DTS：`boards/my_board/board.dts`

见 §5（同上，复制即用）。

### 8.3 CMake 注入（平台工程）

平台工程在 `add_subdirectory(mini_tree)` 之前调用统一注册函数：

```cmake
include(${MINI_TREE_DIR}/cmake/mini_tree.cmake)
mini_tree_register(
    DTS             ${CMAKE_CURRENT_SOURCE_DIR}/boards/my_board/board.dts
    DTSI            ${CMAKE_CURRENT_SOURCE_DIR}/boards/my_board/dtsi
    DRIVERS         ${CMAKE_CURRENT_SOURCE_DIR}/boards/my_board/drivers
    VENDOR_INC_DIRS ${CMAKE_CURRENT_SOURCE_DIR}/boards/my_board/vendor_inc)
```

| 参数 / 变量 | 作用 |
| :--- | :--- |
| `DTS` | 完整板级 `.dts` 入口（可多个，第一个生效） |
| `DTSI` | 板级 `dtsi/` 目录或文件（SoC 骨架等） |
| `DRIVERS` | 平台自有 vfs / 产品驱动扫描目录 |
| `VENDOR_INC_DIRS` | 厂商头（dt-bindings 之外的宏）额外 `-I` |
| `MINI_TREE_BOARD_PORT` | 可选：指向调用 `mini_tree_register()` 的 `.cmake` |

---

## 9. 应用层接入

设备树只负责“声明有哪些硬件、怎么连”，把业务真正跑起来的 HAL 实现、启动入口、异常处理和编译配置都在 [`porting/`](../../porting/README.md) 里：

- [`porting/template/`](../../porting/template/) — 可直接复制到新工程根目录的骨架（CMake、板级 DTS/config、HAL 强覆盖模板、`main.c` / 异常处理）。
- [`porting/CHECKLIST.md`](../../porting/CHECKLIST.md) — 从工程接入到 HAL 实现的完整勾选清单。
- [getting_started.md §6 点火时序](getting_started.md#6-点火时序) — `mini_tree_init()` + `mini_tree_start_with_schedule()`。
- [driver_guide.md](driver_guide.md) — 驱动 `DRIVER_REGISTER` 与 compatible 绑定。

**应用代码本身跨平台零改动**：DTS 声明外设与属性，HAL 把底层接上，业务任务只通过 `device_*` / VFS ioctl 访问设备。板级强符号必须放进 `OBJECT` 库，否则覆盖不了 `libmini_tree.a` 里的 `MINI_WEAK` 桩。

## 10. 验证流程

1. **genconfig**：`.config` → `config.h`，确认 `CONFIG_*` 与选择一致。
2. **dtc-lite**：编译期自动跑；检查生成 `<build>/generated/board/mini_tree/board_nodes.h` 里出现 `DEV_ID_bmp280`，`dt_config_gen.h` 里 `DTC_GEN_COUNT_MT_BMP280 >= 1`。
3. **编译**：编 `mini_tree` 静态库，确认 `board_driver_probe_bmp280` 被收录、无未定义符号（`board_dev_get` 来自生成的 `board_devtable.c`）。
4. **运行**：`board_driver_probe_all()` 在启动早期遍历，日志应打出 `bmp280 probed @0x76 on i2c0`。
5. **链接**：接平台链接脚本即可（`ERR_BASE` 已内置于 `status.h`，无需额外链接脚本）。

---

## 11. 常见坑与排查

| 现象 | 原因 | 解决 |
| :--- | :--- | :--- |
| `DEV_ID_xxx` 未生成 | 节点 `status="disabled"` 或未 include 模板 | 板级 `&label { status = "okay"; }` 打开 |
| `&label { status="okay" }` 覆盖后节点仍是 `DISABLED` / 频率没写进去 | **标签 `label` 未在任一 dtsi 声明**，dtc-lite 不报错而是**虚空创生**一个孤儿节点挂到 `/soc`，覆盖没落到目标节点 | 给目标节点补上标签，如 `cpu0: cpu@0 { ... }`，确保 `&cpu0` 精确命中；`git diff` 对比 `board_devtable.c` 里 `.status` / 属性确认生效 |
| probe 未被调用 | `DRIVER_REGISTER` 的 compat 与 dtsi `compatible` 不一致（空格/大小写） | 严格一致；重跑 dtc-lite |
| 池溢出 / `MINI_ERR_NOMEM` | 板级节点数 > 预期 | `DTC_GEN_COUNT_*` 自动跟随节点数，检查是否漏开节点 |
| 驱动找不到总线 | `board_dev_get(DEV_ID_i2c0)` 返回错误 | 确认 `i2c0` 节点 `status="okay"` 且在 `board_nodes.h` 有枚举 |
| 改了 dts 不生效 | 增量构建未重跑 dtc-lite | 清理 `<build>/generated` 或触发 CMake reconfigure（`.config` / dts 为 `CONFIGURE_DEPENDS`） |
| 厂商宏找不到 | dt-bindings 路径未包含 | 放 `board/dt-bindings/` 或用 `VENDOR_INC_DIRS` |
| **`DEV_ID_COUNT == 1`、设备树只剩一个根节点，构建却 0 error** | 把 `.dtsi` 放进了 `-I` / `VENDOR_INC_DIRS` 搜索路径再用 `#include` 引：`compiler.py:_is_extra_header()` 判定它属于额外头，于是只走 `cpp -dM` 提宏，**节点被整段丢弃且不报错** | `.dtsi` 不放 `-I`；SoC 节点直接内联进 `board.dts`，或放非 `-I` 的 `DTSI` 目录用 `/include/` 引入；`-I` 只放纯 C 宏头 |

> **调试提示**：生成物是普通 C 表，直接用 `arm-none-eabi-nm` / 文本 grep `<build>/generated/board/mini_tree/board_probe.c` 看 probe 表是否含你的驱动；`board_nodes.h` 可直接打开看 ID 枚举。**`DEV_ID_COUNT` 是最快的健康指针**：等于 1 就是节点没进来，先查 include 路径。

### 11.1 通用化：三类"构建通过但功能不对"的静默坑

移植里最贵的 bug 不是编译报错，而是**编译、链接、生成全过，硬件却没反应**。它们有三个共同特征：① 不产生 error/warning；② 表象是"某块功能整体失效"而非单点异常；③ 根因都在**构建系统/启动约定**而非业务逻辑。抽象成三类，遇到时按类排查：

| 类别 | 通用机理 | 快速自检 |
| :--- | :--- | :--- |
| **A. 输入被当成另一类东西解析**（本节 `-I` / `.dtsi`） | 同一份文件被放进错误类别的通道（头文件通道 vs 节点通道），解析器只取通道认可的片段，其余**静默丢弃** | 看生成物计数：节点数 / `DEV_ID_COUNT` / 各 `DTC_GEN_COUNT_*` 是否符合预期 |
| **B. 覆盖没真正生效**（`OBJECT` 库 vs `STATIC` 库） | 弱符号桩在静态库里，链接器只按需抽出被引用的 `.o`；板级强实现若也进静态库却无人引用，就不会被抽出来链接，弱桩胜出 → "编过但没反应" | `nm` / `.map` 看符号到底解析到板级实现还是 `libmini_tree.a` 的 `MINI_WEAK` 桩 |
| **C. 隐含前提没建立**（时钟 / 默认主频） | 外设依赖一个未在代码里显式建立的全局前提（主频）；芯片厂商模板常给保守默认值，前提错了不会报错，只会让所有派生量成比例出错 | 上电后实测一个可观测派生量（如 UART 波特率、tick 周期）反推前提是否正确 |

这三类的完整排查流程、CLI/API 自检命令与"最小可观测回路"方法，见 [`porting/PORTING_GUIDE.md`](../../porting/PORTING_GUIDE.md) §4；逐项勾选见 [`porting/CHECKLIST.md`](../../porting/CHECKLIST.md)。

---

## 12. 板级需要覆盖的接口

所有允许板级强覆盖的接口都在头文件里标了 `MINI_WEAK`，未实现返回 `MINI_ERR_NOTSUPP`：

| 层 | 覆盖内容 | 模板 / 位置 |
| :--- | :--- | :--- |
| `arch/` | 架构原语与系统节拍（按 `CONFIG_PLATFORM_*` 选编） | `arch/{arm/cortex-m,riscv,esp,stub}/` |
| `hal/` | 外设 HAL（gpio/uart/spi/i2c/can/adc/dac/tim/…）、`hal_amp` 中断控制、`hal_platform_safety` 安全停机 | [`porting/template/hal/`](../../porting/template/hal/) |
| 后端 | RT-Thread `rt_hw_board_init` / mini-os `mini_tree_platform_mismatch` | `core/src/mini_backend_*.c` |

调度器节拍：ARM 默认 SysTick（`arch/arm/cortex-m/arch_tick.c` 弱实现）；RISC-V 走 `chosen { scheduler-tim }` 或强覆盖 `arch_tick_init`。板级只在自己的节拍 ISR 里调 `arch_tick_irq_handler()`，不要覆盖它。

板级强实现必须进 `OBJECT` 库或直接编进可执行目标，否则静态库里的弱符号不会被覆盖。具体步骤见 [`porting/CHECKLIST.md`](../../porting/CHECKLIST.md)。

## 13. 相关文档

- [../../porting/README.md](../../porting/README.md) — 板级移植总入口（集中索引所有外部需修改/复制的模板位置）
- [../../porting/CHECKLIST.md](../../porting/CHECKLIST.md) — 芯片移植 Markdown 清单（按分类逐项勾选）
- [driver_guide.md](driver_guide.md) — 驱动编写规范（probe/remove、dev_lifecycle、fops）
- [architecture.md](architecture.md) — 分层与启动时序
- [getting_started.md](getting_started.md) — 构建与集成
- [memory_footprint.md](memory_footprint.md) — 内存/flash 基准与裁剪开关

> 本文合并了原 `board_devicetree.md`（设备树机制概要）与 `porting_guide.md`（移植总步骤），相关内容已并入上文各节。

---

> 本文取代并集中了原先散落在 architecture / getting_started / patterns / service_spec / design_decisions 中的设备树/板级移植片段；示例均按本仓当前 `board/dtsi`、`tools/dts/dtc-lite.py`、`drivers/bmp280` 机制编写。
