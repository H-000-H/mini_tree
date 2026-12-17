# mini-tree 移植指导（逐文件手册）

> **定位**：`porting/` 目录下的专属移植指导，按"每个文件怎么移植"组织。复制 `template/` 到新工程根目录后，逐项对照本文改即可。
> **配套**：进度勾选见 [CHECKLIST.md](CHECKLIST.md)；设备树原理见 [../docs/cn/device_tree_porting.md](../docs/cn/device_tree_porting.md)；模板原件见 [template/](template/)。

---

## 目录（点标题跳到对应文件的移植方法）

| # | 文件 | 作用 | 必改 / 按需 |
| :-- | :--- | :--- | :---: |
| 1 | [`CMakeLists.txt`](#1-cmakeliststxt--工程根) | 工程根，接 mini-tree 与板级 HAL | 必改 |
| 2 | [`board/board_port.cmake`](#2-boardboard_portcmake--板级注入) | 声明 DTS / 外设库给生成器 | 必改 |
| 3 | [`board/config/*.config`](#3-boardconfigconfig--kconfig-配置) | 选平台 / OS / 功能开关 | 必改 |
| 4 | [`board/dts/board.dts`](#4-boarddtsboarddts--板级设备树) | 板级节点与 `status` 打开 | 必改 |
| 5 | [`board/dtsi/<soc>.dtsi`](#5-boarddtsisocdtsi--芯片节点) | SoC 外设节点骨架 | 按需 |
| 6 | [`hal/CMakeLists.txt`](#6-halcmakeliststxt--hal-构建) | HAL 构建目标类型（`OBJECT`！） | 必改 |
| 7 | [`hal/hal_*.c`](#7-halhal_c--外设强覆盖) | 外设强符号实现 | 按需 |
| 8 | [`hal/arch_tick_port.c`](#8-halarch_tick_portc--自定义节拍源) | 自定义调度节拍 | 按需 |
| 9 | [`User/main.c`](#9-usermainc--主入口与时钟) | 主入口 + 主频配置 | 必改 |
| 10 | [`User/it_template.c`](#10-userit_templatec--异常处理) | NMI / HardFault 等异常钩子 | 必改 |
| — | [专题 A 三类静默坑](#专题-a-三类静默坑非静默加固与排查) | 构建过但没反应的通病 + 非静默加固 | **重点** |
| — | [专题 B 移植验收顺序](#专题-b-移植验收顺序) | 建议的点火顺序 | 必读 |

### 工程文件树（复制后应有这些）

```
<proj>/
├── CMakeLists.txt              <- 1
├── board/
│   ├── board_port.cmake        <- 2
│   ├── config/bare.config      <- 3
│   ├── dts/board.dts           <- 4（SoC 节点直接内联，见静默坑 A）
│   ├── dtsi/<soc>.dtsi         <- 5（可选，不放 -I）
│   └── dt-bindings/            <- #include <dt-bindings/...> 的宏头
├── hal/
│   ├── CMakeLists.txt          <- 6（OBJECT 库）
│   ├── hal_gpio.c ...          <- 7（用到哪些留哪些）
│   └── arch_tick_port.c        <- 8（默认不编）
└── User/
    ├── main.c                  <- 9
    └── it_template.c           <- 10
```

---

## 1. `CMakeLists.txt` — 工程根

- **作用**：把 mini-tree 加进工程；在 `add_subdirectory` **之前**注入板级 DTS / Kconfig；链接 `mini_tree` + `board_hal`。
- **从哪复制**：[`template/CMakeLists.txt`](template/CMakeLists.txt)。

**必改项**

| 变量 | 填什么 | 错了会怎样 |
| :--- | :--- | :--- |
| `MINI_TREE_DIR` | 本仓路径，默认 `${CMAKE_CURRENT_SOURCE_DIR}/lib/mini-tree`，可用 `-DMINI_TREE_DIR=` 覆盖 | 找不到 `add_subdirectory` |
| `MINI_TREE_BOARD_PORT` | `${CMAKE_CURRENT_SOURCE_DIR}/board/board_port.cmake` | 板级 DTS 不生效，用中间件占位表 |
| `KCONFIG_DOT` | `${CMAKE_CURRENT_SOURCE_DIR}/board/config/bare.config`（或 freertos/mini_os/rtthread 对应文件） | genconfig 无输入，平台/后端选不上 |

**可抄骨架**（顺序不能换）

```cmake
cmake_minimum_required(VERSION 3.22)
project(my_board LANGUAGES C CXX ASM)

set(MINI_TREE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/lib/mini-tree" CACHE PATH "")
set(MINI_TREE_BOARD_PORT "${CMAKE_CURRENT_SOURCE_DIR}/board/board_port.cmake")
set(KCONFIG_DOT "${CMAKE_CURRENT_SOURCE_DIR}/board/config/bare.config")

# 必须先注入 DTS / Kconfig，再 add_subdirectory
add_subdirectory("${MINI_TREE_DIR}" mini_tree)
add_subdirectory(hal)

add_executable(${PROJECT_NAME}
    User/main.c
    User/it_template.c
    # Startup/startup_xxx.S       芯片启动文件
    # board/linker/xxx.ld         链接脚本，走 target_link_options 传 -T
)
target_link_libraries(${PROJECT_NAME} PRIVATE mini_tree board_hal)
```

- **验证**：`cmake -S . -B build` 0 error；构建日志出现 genconfig 与 dtc-lite 调用。genconfig 失败会直接 `FATAL_ERROR`（`CMakeLists.txt:76`）。

## 2. `board/board_port.cmake` — 板级注入

- **作用**：告诉生成器 DTS 入口在哪；`dtsi`、`dt-bindings` 按 `board.dts` 所在目录自动推断。
- **从哪复制**：[`template/board/board_port.cmake`](template/board/board_port.cmake)。

**`mini_tree_register()` 全参数**（真实签名见 `cmake/mini_tree.cmake:98`）

| 参数 | 取值 | 说明 |
| :--- | :--- | :--- |
| `DTS` | 文件 | 板级 `.dts` 入口，可多个（第一个生效） |
| `DTSI` | 文件或目录 | 外部 `.dtsi` 片段；目录自动展开 `*.dtsi` |
| `BINDINGS_DIR` | 目录 | dt-bindings 根，对应 `#include <dt-bindings/...>` |
| `DRIVERS` | 目录 | 平台自有驱动，扫描 `DRIVER_REGISTER` / `MINI_MAGIC_REGISTER` |
| `DRIVER_FILES` | 文件 | 单个驱动文件，用法同上 |
| `VENDOR_INC_DIRS` | 目录 | **只放厂商 C 宏头**，dtc-lite 走 `-I`（见静默坑 A） |
| `VENDOR_DEFINES` | 宏 | dtc-lite 走 `-D` |
| `LIB` | `<name> <path>` 成对 | 本地路径或 git URL；OS / 第三方库 |

- 可多次调用，列表累加。用 RTOS 时在此追加，例如 `mini_tree_register(LIB freertos "/path/to/FreeRTOS-Kernel")`。
- **验证**：构建日志出现 dtc-lite 的 DTS 路径与 extra `-I`，与预期一致。

## 3. `board/config/*.config` — Kconfig 配置

- **作用**：选平台 `CONFIG_PLATFORM_*`、OS 后端 `CONFIG_OS_*`、功能开关。
- **从哪复制**：[`template/board/config/bare.config`](template/board/config/bare.config)；其它后端参考 `test/board/config/{freertos,mini_os,rtthread}.config`。

**平台（六选一）**：`CONFIG_PLATFORM_ARM_CM7` / `ARM_CM4F` / `ARM_CM3` / `ARM_CM0` / `RISCV` / `ESP32`
**后端（四选一）**：`CONFIG_OS_BARE` / `OS_MINI_OS` / `OS_FREERTOS` / `OS_RTTHREAD`
**多核**：`CONFIG_CPU_CORES=<N>`，需实现 `hal_cpu_get_id()` / `hal_cpu_emergency_stop_all_cores()`。

**最小裸机配置**（模板真实内容）

```cmake
CONFIG_PLATFORM_ARM_CM4F=y
CONFIG_CPU_CORES=1
CONFIG_OS_BARE=y
CONFIG_OS_BARE_MAX_QUEUES=0
CONFIG_OS_BARE_QUEUE_BUF_SZ=2048
CONFIG_XTASK_COOP=y
CONFIG_XTASK_TICK_WHEEL=32
CONFIG_SYSTEM=y
CONFIG_SYS_LOG_USE_MINI_LOG=y
CONFIG_MINI_LOG_MAX_LEN=128
CONFIG_MINI_LOG_RING_SIZE=512
```

- 用 FreeRTOS 时把 `CONFIG_OS_BARE=y` 换成 `CONFIG_OS_FREERTOS=y`，并加 `CONFIG_FREERTOS_HEAP_SIZE=32768`；RT-Thread 用 `CONFIG_OS_RTTHREAD=y` + `CONFIG_RTT_HEAP_SIZE=32768`。
- `CONFIG_SYSTEM`、`CONFIG_SYS_LOG_USE_MINI_LOG` 是日志与运行时基础，别关。
- **验证**：生成的 `config.h` 里 `CONFIG_PLATFORM_*` 与 `CONFIG_OS_*` 各恰好一个为 1，`CONFIG_CPU_CORES` 与芯片核数一致。

## 4. `board/dts/board.dts` — 板级设备树

- **作用**：设备树入口——include SoC 节点 + `&label` 打开外设 + 填真实值（基地址 / 主频 / 地址）。
- **从哪复制**：[`template/board/dts/board.dts`](template/board/dts/board.dts)。

**必改项**

| 项 | 填什么 | 依据 |
| :--- | :--- | :--- |
| `/cpus/cpu@0 clock-frequency` | 真实主频 Hz，**必须等于启动代码实际主频** | 见静默坑 C；写了 `cpu@0` 不填会 `#error` |
| `/chosen tick-rate` | 节拍 Hz，典型 1000 | 生成 `DTC_GEN_TICK_RATE_HZ` |
| `/chosen scheduler-tim` | RISC-V 用通用 TIM 时指向 `&timN` | 不配则走 `arch_tick_init` 强覆盖 |
| 外设 `&label { status = "okay"; }` | 真实寄存器基址 / 引脚 / 波特率 | `label` 必须已在某 dtsi 声明，否则静默虚空创生 |

**可抄骨架**（SoC 节点内联——最稳的写法）

```dts
/dts-v1/;

/ {
    compatible = "vendor,my-board";
    #address-cells = <1>;
    #size-cells = <0>;

    cpus {
        #address-cells = <1>;
        #size-cells = <0>;
        cpu0: cpu@0 {
            device_type = "cpu";
            compatible = "vendor,cpu";
            reg = <0>;
            clock-frequency = <72000000>;   /* 与 SystemCoreClock 一致 */
            status = "okay";
        };
    };

    chosen {
        tick-rate = <1000>;
        /* scheduler-tim = &tim0; */   /* RISC-V 用 TIM 时打开 */
    };

    soc: soc {
        compatible = "simple-bus";
        ranges;
        #address-cells = <1>;
        #size-cells = <0>;

        uart0: uart@0 {
            compatible = "mt-uart";
            reg = <0>;
            uart-base  = <0x40013800>;
            uart-clk   = <72000000>;
            uart-baud  = <115200>;
            data-width = <8>;
            parity     = <0>;
            stop-bits  = <1>;
            status = "okay";
        };
    };
};
```

- **⚠ 静默坑 A**：SoC 节点直接内联在本文件，或放非 `-I` 的 `DTSI` 目录用 `/include/` 引入。**绝不能**把 `.dtsi` 塞进 `-I` / `VENDOR_INC_DIRS` 再 `#include`——会被当厂商头只提宏、整段节点丢弃且不报错。
- **验证**：`<build>/generated/board/mini_tree/board_nodes.h` 里 `DEV_ID_cpu0`、`DEV_ID_uart0` 存在，`DEV_ID_COUNT > 1`；`dt_config_gen.h` 里 `DTC_GEN_CPU_CLOCK_HZ == 72000000`、`DTC_GEN_TICK_RATE_HZ == 1000`。

## 5. `board/dtsi/<soc>.dtsi` — 芯片节点

- **作用**：SoC 外设节点骨架，板级用 `&label` 覆盖；真实 SoC 才需要。
- **从哪复制**：[`template/board/dtsi/example-soc.dtsi`](template/board/dtsi/example-soc.dtsi)，改名 `<soc>.dtsi`。

**节点约定**

| 约定 | 说明 |
| :--- | :--- |
| `label: node@x { ... }` | 板级 `&label` 只能命中已声明标签；没标签就静默虚空创生 |
| `status = "disabled"` | 模板里一律 disabled，板级 `&label { status = "okay"; }` 打开；disabled 子树生成期被裁剪 |
| 数值 0 占位 | 基地址 / 引脚 / 时钟留 0 或厂商宏，板级填真实值 |
| 厂商宏 | `/include/ "dt-bindings/..."` 或 `VENDOR_INC_DIRS`（纯宏头）引入 |

**模板节点清单**（`example-soc.dtsi` 真实内容）：`cpus/cpu@0`、`soc`(simple-bus, ranges)、`gpio: gpio@0`、`gpios_pin: gpios-pin@0`、`uart_cap: uart-cap`(host-max / max-xfer / timeout-ms / event-queue)、`uart0: uart@0` + 子节点 `uart0_client`。

**常见静默错**

| 现象 | 原因 | 修法 |
| :--- | :--- | :--- |
| `&cpu0 { status="okay" }` 后节点仍 disabled、`clock-frequency` 没写进去 | dtsi 里写的是 `cpu@0` 没有 `cpu0:` 标签，dtc-lite 不报错而是虚空创生 `/soc/cpu0` 孤儿节点 | 补标签 `cpu0: cpu@0 { ... }` |
| 节点数变 0 | 父节点 `status="disabled"` 沿子链继承，整棵子树被裁剪 | 逐级打开父节点 |

- **验证**：`git diff <build>/generated/board/mini_tree/board_devtable.c`，确认目标节点 `.status` 为 okay、属性已覆盖。

## 6. `hal/CMakeLists.txt` — HAL 构建

- **作用**：把板级 HAL 强符号编进工程，覆盖框架弱桩。
- **从哪复制**：[`template/hal/CMakeLists.txt`](template/hal/CMakeLists.txt)。

**完整内容**

```cmake
file(GLOB HAL_SRCS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/hal_*.c")

add_library(board_hal OBJECT ${HAL_SRCS})
target_link_libraries(board_hal PRIVATE mini_tree_usage)
add_dependencies(board_hal mini_tree_gen)
```

**关键约束**

- 必须 `add_library(... OBJECT ...)`。`STATIC` 库里的 `.o` 只有被引用才进链接，板级强实现无人引用就不会抽出，`libmini_tree.a` 的 `MINI_WEAK` 弱桩胜出 → **编译链接全过、硬件没反应**（静默坑 B）。
- `file(GLOB ... "hal_*.c")` 只收 `hal_*.c`：不用的外设直接删文件；`arch_tick_port.c` 不匹配该模式，默认不编。
- `ERR_BASE` 已内置于 `status.h`，**不需要**额外 `error_symbols.ld`。

- **验证**：`cmake --build build` 后，`nm` 看符号来自板级 `.o`（`T`）而非 `libmini_tree.a`（`W`）；或用专题 A.2 的 CMake `FATAL_ERROR` 自检。

## 7. `hal/hal_*.c` — 外设强覆盖

- **作用**：逐外设实现框架声明的 `MINI_WEAK` 接口。
- **从哪复制**：[`template/hal/`](template/hal/)——去掉 `MINI_WEAK` 的全套强覆盖模板。每个文件顶部 `@note 平台内部约定` 写明应做 / 不应做。

**文件清单与关键契约**

| 类别 | 文件 | 关键约定 |
| :--- | :--- | :--- |
| 基础 | `hal_gpio.c` | `init` 配模式/上下拉/初值；`deinit` 恢复浮空或模拟态；不接管业务 EXTI |
| 基础 | `hal_tim.c` | `init` 只配硬件不启动；`start`/`stop` 控使能；PWM 按 `hal_tim.h` 对齐 |
| 基础 | `hal_iwdg.c` / `hal_wwdg.c` | 独立狗 `init` 只缓存、`start` 首次 open 才启；窗口狗喂狗须在窗口内 |
| 基础 | `hal_rtc.c` | `init`/`open` 保留备份域走时；`close` 不停主计时 |
| 总线 | `hal_uart.c` | `dev_init` 与 `hw_open` 分离；`hal_uart_dev` 挂载控制器字段为 `ctlr`；`read`/`write` 勿缓存栈指针；无 DMA 返回 `MINI_ERR_NOTSUPP` |
| 总线 | `hal_spi.c` | `hal_spi_dev` 控制器字段为 `ctlr`、`dev_init` 第 3 参为 `const struct hal_spi_device_config *`、`hal_spi_sync` 含 `xfer_mode` 参；支持仅 TX / 仅 RX；`dev_hw_close` 保持 CS 高 |
| 总线 | `hal_i2c.c` | `hw_open`/`close` 管时钟；传输校验地址与超时，不吞错误码 |
| 总线 | `hal_can.c` | `hw_open`/`close` 按共享引用计数嵌套；空 FIFO + `timeout==0` 返回 `MINI_ERR_AGAIN` |
| 总线 | `hal_i2s.c` / `hal_usb.c` | I2S 异步回调须触发完成通知；USB 中断由 `hal_usb_irq_enable/disable` 控制 |
| 模拟 | `hal_adc.c` / `hal_dac.c` | ADC `init` 不提前启动；DAC `set_value` 直接写硬件码值（缩放由 vfs-dac 做） |
| 存储 | `hal_flash.c` | 一份移植服务 `vfs-flash`/`mini-log`/`mini-ota`；`write` 不偷偷整页擦 |
| 网络 | `hal_eth.c` | 只做二层帧收发 + MDIO，零 lwIP 依赖 |
| 算力 | `hal_rng.c` / `hal_crc.c` | 不走 VFS；共享寄存器必须互斥 |
| 系统 | `hal_amp.c` | `hal_cpu_emergency_stop_all_cores`、`hal_cpu_get_id`；非 Cortex-M 还须覆盖 `hal_irq_*` 与 `hal_is_in_isr` |
| 系统 | `hal_platform_safety.c` | `hal_platform_critical_hardware_lock`、`hal_pwm_force_stop_all`、`hal_platform_nmi_emergency_stamp` |

- **按需**：用到的外设才留，其余删（glob 自动跟随）。
- **验证**：`CONFIG_*` 对应外设 probe 成功，日志 / 硬件有响应。

## 8. `hal/arch_tick_port.c` — 自定义节拍源

- **作用**：不用默认 SysTick 时强覆盖节拍初始化。
- **从哪复制**：[`template/hal/arch_tick_port.c`](template/hal/arch_tick_port.c)。

**适用场景**：RISC-V 用芯片 mtime / 64 位 SysTick 而不配 `chosen { scheduler-tim }`；Cortex-M 想把 SysTick 留给厂商 HAL 而改用硬件 TIM。走 DTS `scheduler-tim` 或默认 SysTick 时删掉本文件。

**完整骨架**

```c
#include "mini_arch.h"
#include "status.h"

mt_err_t arch_tick_init(uint32_t tick_hz)
{
    if (tick_hz == 0U)
        return MINI_ERR_INVAL;
    /* 按 tick_hz 配并启动硬件节拍定时器，使能中断 */
    /* 中断入口内调用 arch_tick_irq_handler() */
    return MINI_OK;               /* TODO 替换成真实配置 */
}

mt_err_t arch_tick_deinit(void)
{
    /* 停定时器、关中断 */
    return MINI_OK;
}
```

- **⚠**：默认**不在** glob 里，须手动加进 `board_hal` 源列表，否则它的强符号会顶掉 `arch_tick.c` 的默认 SysTick 实现且没配好硬件 → 节拍直接失效。
- **验证**：tick 中断按 `DTC_GEN_TICK_RATE_HZ` 触发；调度器时间片正常推进。

## 9. `User/main.c` — 主入口与时钟

- **作用**：板级时钟初始化 + `mini_tree_init()` + 启动调度。
- **从哪复制**：[`template/User/main.c`](template/User/main.c)。

**完整骨架**

```c
#include "system_init.h"
#include "dt_config_gen.h"        /* DTC_GEN_CPU_CLOCK_HZ */

static void assert_clock_matches_dts(void)
{
    /* board_clock_init() 之后调用；失败立即停机，不留到业务里变成乱码 */
    if (SystemCoreClock != DTC_GEN_CPU_CLOCK_HZ)
        enter_safe_state("clock_mismatch");   /* reason 是字符串，见 it_template.c */
}

int main(void)
{
    board_clock_init();            /* 板级实现：配 HSE/PLL 到目标主频 */
    assert_clock_matches_dts();    /* 非静默加固，可删但建议留 */

    mini_tree_init();
    /* 此处可创建业务线程 / 信号量 / 队列，或 event_bus_subscribe() */
    mini_tree_start_with_schedule();
}
```

- 需要自写主循环时改用 `mini_tree_init()` + `mini_tree_start()` + `while(1){ mini_tree_system_loop(); }`。两个入口都是 `void`，失败路径由框架内部记日志。
- **⚠ 静默坑 C**：厂商启动模板常停在上电默认主频（CubeF1 `SystemInit()` 默认 HSI 8 MHz）。不手动切到 HSE×9 → 72 MHz，所有波特率 / 定时成比例错 → "能跑但乱码"。自检主频 == DTS `clock-frequency`。
- **验证**：串口回环波特率正确；`SystemCoreClock == DTC_GEN_CPU_CLOCK_HZ`；tick 周期符合 `DTC_GEN_TICK_RATE_HZ`。

## 10. `User/it_template.c` — 异常处理

- **作用**：板级必须自己提供的异常入口。
- **从哪复制**：[`template/User/it_template.c`](template/User/it_template.c)。

**真实骨架**

```c
#include "mini_arch.h"
#include "safe_state.h"

#if defined(__riscv)
#define BOARD_ISR_ATTR __attribute__((interrupt("machine")))
#else
#define BOARD_ISR_ATTR
#endif

/* NMI 不能走 enter_safe_state()（它要求 Task 上下文），只打紧急标记 */
BOARD_ISR_ATTR void NMI_Handler(void)
{
    safe_state_nmi_emergency_stamp();
    while (1) { arch_nop(); }
}

/* 永不返回，reason 必须是字符串（透传给用户钩子） */
BOARD_ISR_ATTR void HardFault_Handler(void)
{
    enter_safe_state("HardFault");
}
```

**关键约定**

- RISC-V（如 CH32V307）入口函数须加 `__attribute__((interrupt("machine")))` 或 WCH fast 中断属性；Cortex-M 普通函数签名即可进向量表。
- **不要**自己定义 `SysTick_Handler`：裸机由 `arch/arm/cortex-m/arch_tick.c` 弱实现提供，RT-Thread 由 `mini_backend_rtthread.c` 强实现提供，同为强符号会重复定义。只有自定义节拍源时才覆盖它，并链式调 `arch_tick_irq_handler()`。
- `enter_safe_state()` 的 `reason` 是**字符串**（如 `"HardFault"`、`"clock_mismatch"`），不是错误码。
- **验证**：触发一次 HardFault，进入安全停机而非死循环。

---

## 专题 A. 三类静默坑（非静默加固与排查）

> 共同特征：**编译、链接、生成全过，0 error / 0 warning，硬件却没反应**。根因都在构建系统 / 启动约定，不在业务逻辑。三条都能改成 fail-fast——能报错就别靠人肉排查。

### A.1 输入被当成另一类东西解析（`-I` / `.dtsi`）

| 项 | 内容 |
| :--- | :--- |
| **机理** | dtc-lite 对 `-I`（`VENDOR_INC_DIRS`）目录下的 include 走 `cpp -dM` **只提宏**，节点整段丢弃且不报错。判定在 `tools/dts/dtc_lite/compiler.py:117 _is_extra_header()`，分支在 `:341`。 |
| **现象** | `DEV_ID_COUNT == 1`（只剩根节点）、`DTC_GEN_COUNT_* == 0`、probe 全不跑；构建 0 error。 |
| **最短自检** | 打开 `board_nodes.h` 看 `DEV_ID_COUNT`；等于 1 先查 include 路径，别查业务。 |
| **修法** | SoC 节点直接内联进 `board.dts`，或放非 `-I` 的 `DTSI` 目录用 `/include/` 引入；`-I` 只放纯 C 宏头。 |

**非静默加固**——构建后断言计数，放进 `board_port.cmake` 或根 `CMakeLists.txt` 生成之后：

```cmake
file(READ "${GENERATED_BOARD_DIR}/mini_tree/board_nodes.h" _nodes_h)
if(_nodes_h MATCHES "DEV_ID_COUNT[ \t]+=\?[ \t]*([0-9]+)")
    if(CMAKE_MATCH_1 LESS 2)
        message(FATAL_ERROR
            "DTS 节点未进入生成物 (DEV_ID_COUNT=${CMAKE_MATCH_1})："
            "检查 .dtsi 是否被放进 -I / VENDOR_INC_DIRS；SoC 节点应内联进 board.dts 或用 /include/ 引入。")
    endif()
endif()
```

> `GENERATED_BOARD_DIR` 换成工程实际路径（默认 `<build>/generated/board`）。

### A.2 覆盖没真正生效（`OBJECT` vs `STATIC` 库）

| 项 | 内容 |
| :--- | :--- |
| **机理** | 框架接口是 `MINI_WEAK` 弱桩，在 `libmini_tree.a` 里。链接器**按需抽取**——只有被引用的 `.o` 才进镜像。板级强实现若也编进 `STATIC` 库且无人引用，那个 `.o` 不会被抽出来，弱桩胜出。 |
| **现象** | 编译链接全过、无警告；调用落到默认桩，硬件无反应或函数返回 `MINI_ERR_NOTSUPP`。 |
| **最短自检** | `arm-none-eabi-nm -C build/Debug/xxx.elf \| grep hal_uart_init` —— 期望板级 `.o` 的 `T`；只有 `libmini_tree.a` 的 `W` 就是被 STATIC 库吞了。 |
| **修法** | `board_hal` 改 `add_library(... OBJECT ...)`，`.o` 无条件参与链接。 |

**非静默加固**——CMake 侧断言目标类型 + 链接后断言符号解析：

```cmake
get_target_property(_hal_type board_hal TYPE)
if(NOT _hal_type STREQUAL "OBJECT_LIBRARY")
    message(FATAL_ERROR
        "board_hal 必须是 OBJECT 库（当前 ${_hal_type}）："
        "STATIC 库里的强符号不会被链接，MINI_WEAK 弱桩会胜出，导致硬件无反应。")
endif()

add_custom_command(TARGET <app> POST_BUILD
    COMMAND ${CMAKE_NM} $<TARGET_FILE:<app>>
    COMMAND grep -q " [Tt] hal_uart_init"
    COMMENT "校验 HAL 强符号已覆盖弱桩")
```

> `<app>` 换成可执行目标名；要查多个符号就逐个 grep 关键 `hal_*`。

### A.3 隐含前提没建立（时钟 / 默认主频）

| 项 | 内容 |
| :--- | :--- |
| **机理** | 波特率、定时、PWM 都由"系统主频"派生，而主频这个全局前提**没有在代码里显式建立**。厂商模板常给保守默认值（CubeF1 `SystemInit()` 默认 HSI 8 MHz）。前提错了不报 error，只让派生量成比例错——偏差恰好 9 倍就是 8↔72 MHz。 |
| **现象** | 能跑、逻辑正常，但串口乱码 / 定时偏差成固定倍数。 |
| **最短自检** | 实测一个可观测派生量（串口回环波特率 / tick 周期），反推主频，**再查业务逻辑**。 |
| **修法** | `board_clock_init()` 里显式配 HSE/PLL 到目标值，并与 DTS `clock-frequency` 一致。 |

**非静默加固**——启动早期断言，不符就停机（代码见第 9 节）。`SystemCoreClock` 是 CMSIS 通用变量；非 CMSIS 平台换成芯片实际的主频获取方式（读寄存器 / 厂商 HAL getter）。

### A.4 三者通用规律

| 特征 | A 输入被误解析 | B 覆盖没生效 | C 前提没建立 |
| :--- | :--- | :--- | :--- |
| 表象 | 功能整体缺失（无设备） | 功能整体无反应（跑桩） | 功能在但数值系统性偏差 |
| 为何静默 | 通道只取认可片段 | 链接器按需抽 `.o` | 无 error，派生量悄悄错 |
| 最短自检 | `DEV_ID_COUNT > 1` | `nm` 看 `T` vs `W` | 回环测波特率反推主频 |
| 非静默手段 | 构建后断言计数 | `FATAL_ERROR` 断言 `OBJECT` 类型 + 符号 | 上电断言主频 == DTS |

**排查顺序**：先 A（生成物对不对）→ 再 B（链接对不对）→ 最后 C（前提对不对）。前两层是纯构建 / 静态检查，几分钟内排除一大半"没反应"。

## 专题 B. 移植验收顺序

按此顺序点火，每层过了再进下一层，把静默坑挡在最早阶段：

| # | 层 | 动作 | 通过标准 |
| :-- | :--- | :--- | :--- |
| 1 | 构建 | `cmake -S . -B build && cmake --build build` | 0 error / 0 warning |
| 2 | 设备树（A） | 打开 `board_nodes.h` | `DEV_ID_COUNT > 1`，目标 `DEV_ID_*` 存在 |
| 3 | 链接（B） | `nm` 查 `hal_*`；确认 `board_hal` 为 OBJECT | 板级 `T` 强符号，无 `W` 桩胜出 |
| 4 | 时钟（C） | 上电串口回环 | 波特率正确，`SystemCoreClock == DTC_GEN_CPU_CLOCK_HZ` |
| 5 | 运行 | `mini_tree_init()` → 建对象 → `mini_tree_start_with_schedule()` | 目标外设 probe 成功、硬件有响应 |
| 6 | 异常 | 触发 HardFault | 进入安全停机，不死循环 |

每层都配一条 fail-fast 断言（见专题 A），让下一层出问题时立刻定位，不回到起点怀疑业务代码。

## 相关文档

- [README.md](README.md) — `porting/` 总入口与文件索引
- [CHECKLIST.md](CHECKLIST.md) — 勾选式移植清单
- [../docs/cn/device_tree_porting.md](../docs/cn/device_tree_porting.md) — 设备树机制与常见坑
- [template/](template/) — 可直接复制的移植模板
