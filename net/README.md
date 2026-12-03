# net 层线程模型与启动流程

本文说明 `net/port/` 下各协议模块的**线程安全边界**和**启动顺序**，供上层（应用、RTOS 任务、测试）接入时参考。

---

## 一、启动流程

### NO_SYS=1（裸机，`CONFIG_SYS=y`）

```c
lwip_init();                    /* 初始化协议栈 */
netif_add(&nif, &ip, &mask, &gw, NULL, your_netif_init, ethernet_input);
netif_set_up(&nif);
netif_set_link_up(&nif);

for (;;) {
    sys_check_timeouts();       /* 协议栈定时器 (重传/保活/ARP 老化) */
    your_netif_poll(&nif);      /* 网卡收包: 驱动自己的轮询 */
}
```

- **所有 API 必须在同一个上下文调用**（主循环 / 单任务），没有内核对象参与。
- `tcp_client` / `tcp_server` 内部的 `LOCK_TCPIP_CORE()` 在此模式下展开为空宏。

### NO_SYS=0（RTOS，`CONFIG_SYS` 未选）

```c
tcpip_init(NULL, NULL);         /* 内部完成 lwip_init + 创建 tcpip 线程 */

/* 之后可以在任意任务里调用 net/port 的 API */
```

- `tcpip_init` 只需调用一次，重复调用会重复建线程。
- 协议栈定时器、收包、`tcpip_callback` 队列全部由 tcpip 线程推进，**应用不需要（也不应该）再调 `sys_check_timeouts`**。
- 网卡收包由驱动在**自己的中断/轮询**里调 `netif->input()`，与 tcpip 线程通过 lwIP 的 mbox 交互。

---

## 二、线程安全边界

`net/lwipopts.h` 在 `NO_SYS == 0` 时开启 `LWIP_TCPIP_CORE_LOCKING = 1`，因此应用任务可以直接调用 lwIP API —— 前提是**调用点持有 core 锁**。

### 已加锁（调用方无需额外加锁）

| 模块           | API                                                        | 说明                                                                        |
| ------------ | ---------------------------------------------------------- | ------------------------------------------------------------------------- |
| `tcp_client` | `tcp_client_start` / `tcp_client_stop` / `tcp_client_send` | 内部 `LOCK_TCPIP_CORE()` 包住 `tcp_new`/`tcp_connect`/`tcp_write`/`tcp_close` |
| `tcp_server` | `tcp_server_init` / `tcp_server_send`                      | 同上                                                                        |

> 这些锁在 `NO_SYS=1` 下展开为空宏，**对裸机零开销**。  
> 回调（`connected` / `recv` / `sent` / `err`）本身运行在 tcpip 线程或主循环上下文，**不要**在回调里再调 `LOCK_TCPIP_CORE()`（会自死锁）。

### 未加锁（上层需自行串行化）

| 模块                             | 原因                                                                |
| ------------------------------ | ----------------------------------------------------------------- |
| `mqtt_client` / `mqtts_client` | 内嵌 coreMQTT 状态机，内部有 `network_buffer` 与 `MQTTContext_t`，多任务并发会破坏状态 |
| `http_client` / `https_client` | 请求/响应缓冲是实例独占的，`request` 与 `process` 不能并发                          |
| `mqtt_broker`                  | 会话表与订阅表无锁保护                                                       |

**建议**：每个实例只由一个任务驱动（`process`/`read`/`send` 都在同一任务），这是 `NO_SYS=1` 之外最省心的用法。若必须跨任务，由上层用互斥锁包住该实例的所有调用。

### 只读 / 幂等（可跨任务查询）

- `tcp_client_context::is_connected`（`volatile bool`）
- `is_session_connected()` / `is_mqtt_client_connected()` 等状态查询

这些只用于判断，不做同步原语使用。

---

## 三、FIFO 与缓冲

- `tcp_client` 的 `rx_fifo` / `tx_fifo` 是 **SPSC**（单生产者单消费者）：tcpip 线程写 `rx_fifo`，应用任务读；应用任务写 `tx_fifo`，tcpip 线程读。**不要多任务同时读写同一 FIFO**。
- 缓冲大小全部由 Kconfig 控制（`CONFIG_TCP_CLIENT_RX_BUFFER_SIZE` 等），默认值见各头文件。

---

## 四、验证状态

| 后端        | 模式       | 全量结果                  |
| --------- | -------- | --------------------- |
| bare      | NO_SYS=1 | **567 pass / 0 fail** |
| RT-Thread | NO_SYS=0 | **521 pass / 0 fail** |
| mini-os   | NO_SYS=0 | **520 pass / 0 fail** |
| FreeRTOS  | NO_SYS=0 | **521 pass / 0 fail** |

### core lock 与 tx_lock 的加锁顺序（真实根因）

早期"FreeRTOS 的 core lock 要用递归锁"的结论只处理了症状。真正根因是
`tcp_client` 里 `ctx->tx_lock` 与 `lock_tcpip_core` 的**加锁顺序相反**：

- 应用任务 `tcp_client_send`：先拿 `tx_lock`，再拿 core；
- tcpip 线程的 `sent` / `connected` 回调：core 已被持有，还要拿 `tx_lock`。

两条路径交叉就是 ABBA 死锁：`tcpip_thread` 持着 core 永久阻塞在 `tx_lock` 上
（`xStateListItem` 落在 `xSuspendedTaskList` 是无超时阻塞的正常表现），
所有调用方再阻塞在 core 上。

修复：统一为 **core -> tx_lock**；回调只取 `tx_lock` 并调用"假定 core 已持有"
的内部版本，不再重入 core；`tcp_recved` 也放进 core 锁内。池化锁因而不需要
递归，恢复为普通锁。

> **为什么只有 FreeRTOS 先炸**：`CONFIG_TCPIP_THREAD_PRIO=6`、test_runner=5。
> FreeRTOS 数字越大越优先 → tcpip 高于 runner，可在 runner 刚拿到 `tx_lock`
> 时抢占它，形成交叉；RT-Thread/mini-os 数字越小越优先 → 同一组数值下 runner
> 反而高于 tcpip，抢占方向相反，窗口很难命中（mini-os 的非递归锁在 owner 是
> 自己时还直接返回 BUSY 而不阻塞）。这是同一处潜在 bug，不是 FreeRTOS 独有。

### 调试手段

- 固件编译带 `-g`（`run.sh` 的 CFLAGS），Renode 用 `machine StartGdbServer 3333` 起调试服务；
- `test/main/hardfault.c` 是 naked HardFault 黑匣子：不依赖栈，直接把 MSP/PSP/EXC_RETURN、
  异常帧 PC/R0-R3/R12、CFSR/HFSR/MMFAR/BFAR 写到 `0x2407FF00`，**最后写 magic `0xDEADBEEF`**；
  GDB 读取 `p *(struct fault_blackbox*)0x2407FF00`；
- **判据：只有 `magic == 0xDEADBEEF` 才是真 HardFault。** magic 不变说明是死锁 /
  `configASSERT` / 栈溢出钩子这类"停机不是异常"，不要去追寄存器里的衍生地址
  （例如 `0xFFFFFFE0` 就是 `0 - 32`，典型的空基址减结构体偏移，不是真实 fault 地址）；
- `cmake/config/freertos/FreeRTOSConfig.h` 的 `configASSERT` 打印 `file:line` 后关中断死循环。

**未覆盖**：`pppif` / `usbethif` 需要 4G 模组 / USB 硬件。

