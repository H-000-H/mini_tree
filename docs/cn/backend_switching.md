# OS 后端切换注意事项

> 在 mini-os / FreeRTOS / RT-Thread / 裸机（NULL）之间切换时，必须复查的行为差异。

| 项 | 内容 |
| :--- | :--- |
| **读者** | 改 `.config` 或维护多后端的人 |
| **前置** | [getting_started.md](getting_started.md) |
| **相关** | [faq.md](faq.md) · [architecture.md](architecture.md) |

---

## 目录

1. [后端对照表](#1-后端对照表)
2. [切换步骤](#2-切换步骤)
3. [优先级与调度](#3-优先级与调度)
4. [同步与 ISR](#4-同步与-isr)
5. [启动差异](#5-启动差异)
6. [容量与内存](#6-容量与内存)
7. [检查清单](#7-检查清单)

---

## 1. 后端对照表

| 后端 / 注册名 | 实现文件 | 链接依赖 | 任务模型 |
| :--- | :--- | :--- | :--- |
| 裸机（不注册 RTOS） | `core/src/mini_backend_bare.c` | `time_slice/task`（`xtask_coop.c` 或 `xtask_preempt.c`，Kconfig 裸机调度器三选一 `XTASK_NONE`/`XTASK_COOP`/`XTASK_PREEMPT`） | 无调度 / 协作式（默认 `XTASK_COOP`）/ N+1 抢占式 |
| `LIB mini-os <path>` | `core/src/mini_backend_mini_os.c` | `lib/mini-os` 子模块或外部路径 | 抢占（32 级就绪位图 O(1)） |
| `LIB freertos <path>` | `core/src/mini_backend_freertos.c` | 外部 FreeRTOS-Kernel | 抢占 |
| `LIB rt-thread <path>` / `LIB rt-nano <path>` | `core/src/mini_backend_rtthread.c` | 外部 RT-Thread 或 RT-Thread Nano | 抢占 |

裸机后端 (`CONFIG_OS_BARE`) 的任务调度器由 `Kconfig.mini_tree` 的「裸机调度器」choice 三选一（`XTASK_NONE` / `XTASK_COOP` / `XTASK_PREEMPT`）, CMake 据 `.config` 注入 `MINI_TREE_XTASK_*` 宏决定编译 `xtask_coop.c` 或 `xtask_preempt.c`, 源码 `#ifdef` 双重互斥:
- **无调度**（`XTASK_NONE`）— 不编入任何调度器, 应用层自写 `while(1)` 大循环; `CONFIG_XTASK_PREEMPT` 由 Kconfig 自动关闭, core/system 层依赖 xtask 接口无法链接, 固件退化为裸闭包.
- **协调式**（默认, `XTASK_COOP`）— `time_slice/task/xtask_coop.c`, round-robin 时间片轮转, 不可抢占.
- **抢占式**（`XTASK_PREEMPT`）— `time_slice/task/xtask_preempt.c`, N+1 链表多优先级（分组优先级 + CLZ 定位, 可延迟/可休眠/可抢占, 无就绪时精确 WFI）; 已完整实现可编译.

两套实现共用 `xtask.h` 对外 API (`xscheduler_task_create` / `x_scheduler_poll` / `xscheduler_start` 等), 调用方代码无需任何改动. 裸机任务直接用这套 xtask API 创建: 统一接口的 C 式 `mini_task_create_handle` 在裸机后端是 `MINI_ERR_NOTSUPP` 桩（裸机的"任务"是周期回调, 与线程入口语义不同, 刻意不转发）。

内部可移植层：`core/include/mini_backend.h`。它只为仓内代码（board / VFS / bus / core / system / net）在四后端间做编译期分发，**不是对外 API**；业务层推荐直接使用后端原生接口（xtask / mini-os / FreeRTOS / RT-Thread），语义更全，也不会在薄抽象里二次失真。

`lib/` 现状：只保留 **mini-os** 与 **mini-ota** 两个 git 子模块；FreeRTOS、RT-Thread（含 Nano）以及其它第三方库全部由板级 `mini_tree_register(LIB <name> <本地路径>)` 注册，mini-tree 不内置、不联网拉取。

---

## 2. 切换步骤

1. 在顶层 `mini_tree_register(LIB ...)` 中注册目标 RTOS（`freertos` / `rt-thread` / `rt-nano` / `mini-os`）；移除全部注册即回到裸机。
2. 重新 configure。
3. **全量重编**（勿混用旧 `config.h`）。
4. 按下文复查优先级、启动、栈、ISR。
5. 跑一遍关键外设与安全路径。

---

## 3. 优先级与调度

| 后端 | 数值语义 |
| :--- | :--- |
| FreeRTOS | 数值 **越大** 优先级越高 |
| RT-Thread | 数值 **越小** 优先级越高 |
| mini-os | 数值 **越小** 优先级越高（同 RT-Thread，与 FreeRTOS 相反） |
| NULL (协调式, `XTASK_COOP`) | C API 忽略优先级参数 |
| NULL (抢占式, `XTASK_PREEMPT`) | N+1 链表多优先级, 数值越大越优先 |

裸机任务创建路径由 `CONFIG_XTASK_PREEMPT` 控制（属裸机调度器 choice，依赖 `!XTASK_NONE`；choice 默认为 `XTASK_COOP`）：
- **开启（走统一）**：用 `mini_backend.h` 的 C++ 重载 `mini_task_create`.
  - 协调式: `period` 参数即任务周期 ms（裸机无优先级概念, 该位置被**重解释**为周期）.
  - 抢占式: 同重载新增 `priority` 参数（数值越大越优先）, `stack_size` 在裸机下复用为周期.
- **关闭（靠 xtask 自己, 或 `XTASK_NONE` 时强制）**：不编译封装, 直接调 `xscheduler_task_create` / `x_scheduler_poll` 等 xtask 原生 API.
- 裸机 C API `mini_task_create` / `mini_task_create_handle` 恒返回 `MINI_ERR_NOTSUPP`.

> **抢占式开启 (`XTASK_PREEMPT=y`) 时**: C++ 重载仍提供, 但签名切换为带 `priority` 的分支（`stack_size` 复用为周期）; 协调式与抢占式分支在 `（C++ 封装已移除）` 内以 `CONFIG_XTASK_PREEMPT` 区分, 无需业务改调用. 也可走 `XTASK_NONE` 直接裸写 `while` 循环.

同一套业务常量在切换后端时**必须**重新换算，否则会出现「高优先级任务饿死」或倒挂。

---

## 4. 同步与 ISR

- 只使用 `mini_backend.h` 中标明可用于 ISR 的 API（若有）；不确定则假设 **不可** 在 ISR 拿 mutex。
- mini-os 自旋锁由 `inc/critical.h` / `inc/spinlock.h` 统一实现，行为随 `CONFIG_MINI_OS_SMP` 自动切换（单核退化为可重入开关中断，SMP 开启后为关中断 + 同核可重入原子 CAS 自旋锁）；AMP 裸机核间共享数据仍应使用 `MINI_ATOMIC_*`。
- **严禁在多核 SMP 下用“优先级 / 同级不抢占 / 仅关本核中断”做隐式互斥（优先级互斥）**：多核上不同优先级的线程会并发运行且 SMP 默认开启时间片轮转（`MINI_OS_TIME_SLICE`），靠优先级差保护共享资源在多核语义下本身就是错误的。请统一通过 `mini_mutex_*`、`mini_sem_*`、`mini_os_spinlock_*`、`MINI_OS_ENTER_CRITICAL[_STRICT]()` 或 `MINI_ATOMIC_*` 显式同步；若需无痛兼容未改造的遗留单核 UP 代码（强依赖单核优先级串行化），须将其整组相关线程通过 `mini_os_thread_create_affinity[_static]` / `mini_os_thread_set_affinity` 绑定到同一核心并配合 `mini_os_thread_set_timeslice(thread, 0)` 关闭时间片。
- 禁止业务直接 `#include` `semphr.h` / `rthw.h`。

### 4.1 FreeRTOS 接管 SVC / PendSV 中断与 CubeMX 代码的冲突（STM32 实测）

**现象**：切到 `CONFIG_OS_FREERTOS` 后，链接期报 `multiple definition of 'SVC_Handler'` 和 `multiple definition of 'PendSV_Handler'`。

**根因**：FreeRTOS 的任务上下文切换依赖两个内核中断，通过 `FreeRTOSConfig.h` 的宏把处理函数直接占住中断向量表：

```c
#define vPortSVCHandler     SVC_Handler
#define xPortPendSVHandler  PendSV_Handler
```

而 CubeMX 代码生成器（`stm32f1xx_it.c` 等）会**强定义**同名的 `SVC_Handler` 和 `PendSV_Handler` 作为中断服务程序。FreeRTOS 的强符号与 CubeMX 的强符号撞车，链接器报重定义。

**修复（在板级工程侧，不在 mini_tree 仓库内）**：把 CubeMX 生成的 `stm32f1xx_it.c` 里这两个函数改为 `__weak`，让 FreeRTOS 的强符号覆盖它们。这是 STM32 + FreeRTOS 集成的标准做法：

```c
__weak void SVC_Handler(void) { }
__weak void PendSV_Handler(void) { }
```

> 注意：mini_tree 仓库只提供 统一接口与 RTOS 内核，板级中断向量表 / `stm32f1xx_it.c` 由使用方的板级工程提供。该修复应在你自己的板级工程里做，不要回提到中间件。
> 若改用 RT-Thread 后端，同理需确认 `rt_hw_context_switch` / `rt_hw_context_switch_interrupt` 使用的中断（通常是 PendSV）未被板级强符号抢占。
> 若改用 mini-os 后端，板级接线同理需注意：`SysTick_Handler` 转 `mini_os_systick_handler()`、`PendSV_Handler` 转 `pendsv_handler()`（小写，符号在 port.S），且链接脚本需包含 `lib/mini-os/mini-os-heap.ld`。

---

## 5. 启动差异

| 后端 | `mini_tree_start` 之后 |
| :--- | :--- |
| NULL | `for(;;) mini_tree_system_loop();` |
| FreeRTOS | `vTaskStartScheduler();` |
| RT-Thread | `rt_system_scheduler_start();` |
| mini-os | `mini_os_schedule_start();`（`mini_scheduler_start` 内先惰性引导内核：`schedule_init` + idle 线程 + SysTick，再启动调度器） |

不要在 NULL 配置下链接并调用 RTOS 调度器入口。

---

## 6. 容量与内存

- **裸机队列池（仅 OS_BARE）**：`CONFIG_OS_BARE_MAX_QUEUES` 为**基础队列数**（默认 0，不占内存）；开启 `CONFIG_EVENT_BUS` 时**自动 +1**（EventBus 需要一个队列）。手动用 `mini_queue_create` → 在 Kconfig 设基础数。单队列缓冲 `CONFIG_OS_BARE_QUEUE_BUF_SZ`（默认 2048 B）。
- `CONFIG_OS_MUTEX_POOL_SIZE` 需覆盖 `DEV_ID_COUNT`（设备锁）及业务锁。
- **RTOS 堆由 Kconfig 控制**：FreeRTOS 动态堆 `CONFIG_FREERTOS_HEAP_SIZE`（默认 8 KB）、RT-Thread 独立静态堆 `CONFIG_RTT_HEAP_SIZE`（默认 32 KB）；mini-os 采用 O(1) 23 级分箱空闲链表 + 边界标记相邻合并，堆区来自链接脚本（`__mini_os_heap_start`/`__mini_os_heap_end`，无 Kconfig 堆大小，**不计入 bss**，仅全局池头 `s_system_memory` 占 `264 B` UP / `280 B` SMP，容量直接改链接脚本）。
- **mini-os 单核（UP）vs 多核（SMP）底座开销**：单核最简内核仅约 `7.0–7.7 KB Flash / 1.0–1.1 KB 静态 RAM`（全特性含 MPU 约 `26.1 KB / 2.9 KB`）；开启 `CONFIG_MINI_OS_SMP=y`（2 核）增加约 `+3.1–4.5 KB Flash / +1.0–1.3 KB RAM`，之后每增加 1 核约增加 `~892 B` 静态 RAM（详见 [mini-os.md](../../lib/mini-os/docs/mini-os.md) §9 与 [memory_footprint.md](memory_footprint.md)）。
- 任务栈大小随后端栈开销变化，切换后重测水位。

---

## 7. 检查清单

- [ ] `.config` 与生成 `config.h` 一致
- [ ] 注册的 RTOS 与链接的内核 target 一致（无注册即裸机）
- [ ] 无同时编入两个后端 `.c`
- [ ] 裸机后端下「裸机调度器」choice 与预期一致 (`XTASK_NONE` / `XTASK_COOP` / `XTASK_PREEMPT` 三选一; `xtask_coop.c` 与 `xtask_preempt.c` 互斥)
- [ ] 优先级表已按后端换算 (NULL 抢占式: 数值越大越优先)
- [ ] 裸机任务创建路径符合预期 (`CONFIG_XTASK_PREEMPT`: 统一 C++ 重载 or 直接 xtask; `XTASK_NONE` 时强制关闭; 抢占式下重载带 `priority` 分支)
- [ ] 启动路径匹配后端
- [ ] 日志后端（PRINTF/ESP）仍符合预期

---

## 相关文档

- [getting_started.md](getting_started.md) · [service_spec.md](service_spec.md)
- [mini-os.md](../../lib/mini-os/docs/mini-os.md)（mini-os 内核专题） · [memory_footprint.md](memory_footprint.md)（四后端内存基准）
- [design_decisions.md](design_decisions.md)
