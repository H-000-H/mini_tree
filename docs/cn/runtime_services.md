# 运行时服务

> 启动代码用 `mini_tree_init()` → 建对象 → `mini_tree_start_with_schedule()`。本文讲的是启动后可用的横向能力：事件总线、中断下半部、系统层，以及看门狗 / 安全停机。
> 分层总览见 [architecture.md](architecture.md)。

| 项 | 内容 |
| :--- | :--- |
| **读者** | 写业务任务 / 驱动下半部的人 |
| **前置** | [getting_started.md §6 点火时序](getting_started.md#6-点火时序) · [service_spec.md](service_spec.md) |
| **相关** | [fast_path.md](fast_path.md) · [memory_footprint.md](memory_footprint.md) |

---

## 1. 可选模块与默认值

本仓默认配置是**最小构造**：核心（设备模型 / VFS / BUS / HAL）始终编入，其余全部按需打开。

| 模块 | Kconfig | 默认 | 关掉的效果 |
| :--- | :--- | :---: | :--- |
| 系统层 | `SYSTEM` | **y** | `system/` 不编入；依赖它的 WDT / EventBus 一并不可用 |
| 事件总线 | `EVENT_BUS` | **n** | `core/src/event_bus.c` 不编入，`EVENT_SYS_*` 不广播 |
| 中断下半部 | `BH_WORK_QUEUE` | **n** | `bh/work_queue.c` 不编入，主循环不 poll |
| 启动期看门狗 | `SYSTEM_WDT` | **n** | 框架不自动启动 / 喂狗 |
| 安全停机 | `SAFETY_SHUTDOWN` | **n** | 不编入 `system/src/safe_state.c` |
| USB | `USB` | **n** | USB HAL / VFS 不编入 |
| OTA | `MINI_OTA` | **n** | `lib/mini-ota` 不接入 |
| 命令解析 | `SYS_CMD` | **n** | `lib/sys_cmd` 不接入 |
| lwIP | `LWIP` | **n** | `net/` 不接入 |

---

## 2. EventBus

头：`core/include/event_bus.h`。开关 `CONFIG_EVENT_BUS`（默认 n，依赖 `SYSTEM`）。

### 2.1 事件 ID

| 范围 | 宏 | 说明 |
| :--- | :--- | :--- |
| 框架 | `EVENT_SYS_BOOT` / `READY` / `FAULT` / `DEVICE_REMOVED` | 框架语义，业务勿滥用 |
| 用户 | `EVENT_USER_BASE`（`0x1000`）起 | 业务自定义：`EVENT_USER_BASE + n` |

框架只搬运 ID + `uintptr_t arg`，不解释业务含义。

### 2.2 API

| API | 说明 |
| :--- | :--- |
| `event_bus_init()` | 在 `mini_tree_pre_os_init()` 内调用 |
| `event_bus_subscribe(id_min, id_max, cb, user)` | 区间订阅，返回 `mt_err_t` |
| `event_bus_post(id, arg)` / `event_bus_post_from_isr(id, arg, *woken)` | 任务 / ISR 投递 |
| `event_bus_start()` / `event_bus_stop()` | 运行控制 |
| `event_bus_start_poll()` / `event_bus_poll()` | 裸机无调度器时的轮询入口 |
| `event_bus_seal()` | 封口，之后禁止再 subscribe |
| `event_bus_dropped_count()` | 队列满丢弃计数 |

要点：

1. 业务订阅放在 `mini_tree_init()` 返回之后、`mini_tree_start*()` 封表之前。
2. ISR 只用 `post_from_isr()`，回调里不做重活（见 [fast_path.md](fast_path.md)）。
3. `arg` 若为指针，生命周期必须活过回调（静态 / 池化，不要栈指针）。

---

## 3. 中断下半部（BH work queue）

头：`bh/work_queue.h`。开关 `CONFIG_BH_WORK_QUEUE`（默认 n）。

```text
硬件 IRQ
  → 平台 ISR（尽量短）
  → 静态绑定节点 bh_work_queue_submit(handle)
  → RTOS: 下半部线程被唤醒 / 裸机: 主循环 bh_work_queue_poll()
  → 回调 fn(arg)（可 device_ioctl / EventBus / 协议）
```

这是一套**静态节点 + 优先级位图 + FIFO** 的实现；当后端选择 `CONFIG_OS_MINI_OS` 时，`CONFIG_BH_WORK_QUEUE` 自动 `select MINI_OS_WORKQUEUE`，`bh/work_queue.h` 内联转发至 `mini-os` 内核每核无锁 MPSC 工作队列（`src/workqueue.c`，不再编入 `bh/work_queue.c`）。

| API | 说明 |
| :--- | :--- |
| `bh_work_queue_init()` | 初始化池 |
| `bh_work_queue_start()` | 启动下半部线程（裸机走 xtask） |
| `bh_work_queue_bind(node, fn, arg, prio)` | 把静态节点绑定成 handle |
| `bh_work_queue_submit(handle)` | 投递工作项，返回 `mt_err_t` |
| `bh_work_queue_poll()` | 裸机主循环推进（`mini_tree_system_loop()` 内已调用） |
| `bh_work_queue_inited()` / `bh_work_queue_in_isr()` | 状态查询 |

编译门控：`CONFIG_BH_WORK_QUEUE` 打开，且**不是**「裸机 + `CONFIG_XTASK_NONE`」组合——没有调度器又没有主循环时无处推进，直接裁掉。

ISR 里禁止 `printf`、长锁、无界工作。

---

## 4. 系统层与启动 API

头：`system/include/system_init.h`。`system/` 是纯 C 实现。

| API | 作用 |
| :--- | :--- |
| `mini_tree_init()` | Phase 1 + Phase 2：关中断 → 设备树 → EventBus → probe → 框架任务；返回时 EventBus 尚可订阅 |
| `mini_tree_start_with_schedule()` | 封表 + 开中断，并按后端启动调度 / 裸机主循环（正常不返回） |
| `mini_tree_start()` | 只封表 + 开中断后返回，调度或 `while(1)` 由用户接管 |
| `mini_tree_pre_os_init()` / `mini_tree_start_tasks()` | 上述两步的底层原语，供精细控制 |
| `mini_tree_system_loop()` | 裸机主循环单步：喂狗 / 轮询下半部 / EventBus / USB / xtask |
| `mini_task_create_handle()` | `core/include/mini_backend.h`，全后端统一的任务创建接口 |

命令解析已独立为 `lib/sys_cmd`，由 `CONFIG_SYS_CMD`（默认 n）控制；主体仍是纯 C 构建。

---

## 5. 可选安全模块

| 模块 | 实现 | Kconfig | 默认 | 说明 |
| :--- | :--- | :--- | :---: | :--- |
| 启动期 IWDG | `hal/iwdg` | `SYSTEM_WDT` | n | 框架启动期启动并在主循环喂狗；应用自己的看门狗走 `vfs-iwdg` / `vfs-wwdg` |
| 安全停机 | `system/src/safe_state.c` + `hal_platform_safety` | `SAFETY_SHUTDOWN` | n | `enter_safe_state(reason)` 冻结调度 + 关中断 + 硬件闭锁；NMI 用 `safe_state_nmi_emergency_stamp()` |
| 跨核急停 | `hal/amp` | `CPU_CORES > 1` | — | 双核 AMP 时须停所有核输出 |

`enter_safe_state()` 永不返回且**必须带 `reason` 字符串**；NMI 不能调用它（要求 Task 上下文），只能用 emergency stamp。

---

## 6. 缓冲

| 组件 | 路径 | 说明 |
| :--- | :--- | :--- |
| SPSC FIFO / 双缓冲 / 环形 | `algorithm/buffer/` | `fifo_spsc`、`double_buffer_spsc` 等 |

`BUFF_SPSC_CACHE_ALIGN` 默认 0（自然对齐）；多核伪共享场景可用 `-DBUFF_SPSC_CACHE_ALIGN=64` 恢复缓存行对齐。ISR 里是否有界以各头文件注释为准。

---

## 相关文档

- [architecture.md](architecture.md) · [getting_started.md](getting_started.md) · [fast_path.md](fast_path.md)
- [memory_footprint.md](memory_footprint.md) · [amp.md](amp.md)
