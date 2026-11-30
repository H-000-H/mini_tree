# 常见问题 FAQ

> 构建、链接、clangd、probe、后端切换中最常踩的坑。

| 项 | 内容 |
| :--- | :--- |
| **读者** | 所有使用者 |
| **相关** | [getting_started.md](getting_started.md) · [problem_summary.md](problem_summary.md) · [backend_switching.md](backend_switching.md) · [ecosystem.md](ecosystem.md) |

---

## clangd / IDE

### 全文件报错，`compiler_compat.h` not found

1. 是否打开了 **mini_tree 根目录**？
2. 是否有子目录 `compile_flags.txt` 覆盖了根配置？（应删除子目录那份）
3. 重启 Clangd。

### `SYS_LOG backend not configured`

`config.h`（或 `ide/stubs/config.h`）需定义 `CONFIG_SYS_LOG_USE_MINI_LOG` 或 `CONFIG_SYS_LOG_USE_ESP`。

### `device_id_t` / `DEV_ID_COUNT` 未知

缺少 dtc-lite 生成头。IDE 依赖 `ide/stubs/board_nodes.h`；真机构建把 generated 目录加入 `-I`。

### ETL / `etl/string.h` not found

ETL 是 **上层 C++ 基础库**，**不再随仓 vendor**：配置期由 `cmake/etl.cmake` 用 FetchContent 拉取 `MINI_TREE_ETL_VERSION`（默认 20.48.1），随后链入 `mini_tree`。离线/内网构建时传 `-DMINI_TREE_ETL_LOCAL=ON -DMINI_TREE_ETL_LOCAL_DIR=<checkout>`。

若 IDE 仍报 `etl/string.h` not found：先配置一次让 ETL 拉到 `${CMAKE_BINARY_DIR}/_deps/` 下，再刷新 `compile_commands.json`；离线时确认 `MINI_TREE_ETL_LOCAL_DIR` 指向的 checkout 里有 `include/etl/`。详见 [ecosystem.md](ecosystem.md)。

### 能不能用 Keil 当主 IDE？

**本仓库不提供、不跟进传统 Keil 5 作为主 IDE。** 若客户强制要工程文件，降级路径是：CMake 生成头之后，用 **Python 自动生成 `.uvprojx`**（远古有过类似做法，现不维护）。日常还是用 Cursor / VS Code / CLion / Qoder 更顺手；想用 Keil 的话直接上 Keil Studio（我试过能用，见 [keil_integration.md](keil_integration.md)）。

---

## 构建与链接

### HAL 调用总是 `MINI_ERR_NOTSUPP`

平台强符号未链入，仍在用中间件 weak 空实现。检查目标源文件列表与链接顺序。

### `hal_usb_*` poisoned

实现文件须先 `#define HAL_USB_IMPL` 再 `#include "hal_usb.h"`。

### 调用 `hal_can_*` 等报 poisoned

应走 `can_bus_*`；仅 bus 实现文件定义 `CAN_BUS_IMPL`（或对应宏）。

### `ERR_PTR` / 链接缺 `ERR_SECTION_BASE`

`ERR_SECTION_BASE` 由 `mini_tree/error_symbols.ld` 的 `PROVIDE(ERR_SECTION_BASE = 0xFFFFF000)` 提供（给错误码段分配固定地址），`status.h` 用 `extern const char ERR_SECTION_BASE` + `&ERR_SECTION_BASE` 取地址。

mini_tree 仓库只产静态库、从不出 elf，因此**不能在 mini_tree 的 `CMakeLists.txt` 里加 `-T`**——链接脚本参数只在最终出 elf 的板级工程生效。修复必须在**板级工程的 toolchain 链接参数**里追加第二个 `-T`（链接器支持多个 `-T`，脚本合并）：

```cmake
# 板级工程 cmake/gcc-arm-none-eabi.cmake (或等价 toolchain)
set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -T \"${CMAKE_SOURCE_DIR}/mini_tree/error_symbols.ld\"")
```

`${CMAKE_SOURCE_DIR}` 指板级工程根；若 mini_tree 放在其它相对路径，按实际位置调整。等价做法：平台自行 `PROVIDE(ERR_SECTION_BASE=…)` 提供该符号亦可。

### `multiple definition of 'SVC_Handler'` / `'PendSV_Handler'`（FreeRTOS 后端）

FreeRTOS 经 `FreeRTOSConfig.h` 的 `vPortSVCHandler` / `xPortPendSVHandler` 宏占住这两个中断向量；CubeMX 生成的 `stm32f1xx_it.c` 也强定义了同名函数，导致重定义。把板级 `stm32f1xx_it.c` 里这两个函数改为 `__weak` 即可。详见 [backend_switching.md](backend_switching.md) 第 4.1 节。

---

## 设备树与 Probe

### `board_driver_probe_all` 失败很多

查 DTS `status`、时钟属性是否展开为 0、compatible 是否与 `DRIVER_REGISTER` 一致、依赖 `deps` 是否先 probe。

### 改了驱动宏但表没变

清理构建目录，确保 CMake 依赖到了该 `.c`，dtc-lite 重新跑。

---

## 运行时

### 裸机无调度

`CONFIG_OS_BARE` 下用 `mini_tree_system_loop` + 裸机调度器（`x_scheduler` / `x_task`，见 `time_slice/task/xtask.h`）。调度器由 `Kconfig.mini_tree` 的「裸机调度器」choice 三选一：`XTASK_NONE`（自写 `while(1)`）/ `XTASK_COOP`（协调式 `xtask_coop.c`，默认）/ `XTASK_PREEMPT`（抢占式 `xtask_preempt.c`，已完工可编译）。不要调用 `vTaskStartScheduler`。

### 切 RTOS 后优先级行为相反

见 [backend_switching.md](backend_switching.md)：FreeRTOS 与 RT-Thread 优先级数值语义相反。

### 复位后异常、上电正常

查全局构造、WDT、外设时钟门控、链接段；清单见 [problem_summary.md](problem_summary.md)。

---

## 相关文档

- [debug_monitor.md](debug_monitor.md) · [device_tree_porting.md](device_tree_porting.md)
- [usage.md](usage.md) · [ecosystem.md](ecosystem.md)
