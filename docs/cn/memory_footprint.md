# 内存与 Flash 占用基准

> 静态占用（`arm-none-eabi-size` / ELF 段）与默认裁剪清单。本文随最新代码重写：
> 结构体排布优化、Kconfig 默认关闭策略、锁池/设备锁按需分配均为当前实现口径。

| 项 | 内容 |
| :--- | :--- |
| **读者** | 评估 RAM/Flash 成本、裁剪固件 |
| **相关** | [getting_started.md](getting_started.md)（构建）· [design_decisions.md](design_decisions.md)（裁剪偏好）· [net.md](net.md) |

---

## 1. 段布局与统计口径

| 段 | 说明 |
| :--- | :--- |
| `text` / `rodata` | 代码与只读数据（占 Flash） |
| `data` | 已初始化全局变量（Flash 存初值 + RAM 运行占位） |
| `bss` | 零初始化全局变量（仅占 RAM，不占 Flash） |
| `*.noinit` | 不被启动代码清零的 RAM（看门狗/RTC 等） |
| `.log_*` | 日志注册表（关日志后移除） |

- **静态 RAM = `data` + `bss`**；堆若为静态数组则计入 `bss`（见 §4）。
- 所有数据来自 `arm-none-eabi-size` / `nm -S` / `pahole`，工具链与编译选项变化会让绝对值漂移，**比较时看相对差**。

---

## 2. 默认裁剪项（Kconfig 默认值）

> 配置项统一收口在 `Kconfig.mini_tree`（`Kconfig.non_esp` / `Kconfig.projbuild` 仅作入口 source 同一份），已无 `Kconfig.local`。

| 配置 | 默认 | 说明 |
| :--- | :--- | :--- |
| `CONFIG_SYSTEM` | `y` | 系统运行时核心（两阶段启动/任务管理） |
| `CONFIG_SYSTEM_WDT` / `CONFIG_SAFETY_SHUTDOWN` | `n` | 看门狗 / 安全停机按需开启 |
| `CONFIG_EVENT_BUS` / `CONFIG_BH_WORK_QUEUE` / `CONFIG_SYS_CMD` | `n` | 可选运行时模块；仅显式 `=y` 才编入（ESP-IDF 路径同样） |
| `CONFIG_USB` | `n` | USB Device 子系统；开启后 `USB_TINYUSB` 默认 `y` |
| `CONFIG_USB_CDC` / `USB_HID` / `USB_NET` / `USB_MSC` / `USB_VENDOR` | `n` | 各类按需开启；只开 CDC/HID 不再带 ECM/RNDIS 描述符与网卡节点 |
| `CONFIG_LWIP` | `n` | lwIP 总开关 |
| `LWIP_NETCONN` / `LWIP_SOCKET` | `n` | Socket / Netconn API 默认关，按需开启 |
| `LWIP_DHCP` / `LWIP_DNS` / `IP_FRAG` / `IP_REASSEMBLY` / `LWIP_NETIF_*_CALLBACK` | `n` | 可选协议/特性默认关；开启 `LWIP` 仅保留 TCP/UDP/ARP/IPv4/ICMP/校验和等核心 |
| `LWIP_ALTCP*` / `NET_HTTP_USE_COREHTTP` / `NET_MQTTS_USE_COREMQTT` | `n` | 扩展网络（TLS/HTTP/HTTPS/MQTTS/Broker）全部默认关，均在 `Kconfig.mini_tree` 的 `if LWIP` 段 |
| `CONFIG_OS_MUTEX_POOL_SIZE` / `CONFIG_OS_SEM_POOL_SIZE` | `0` | 非网络 RTOS 构建整块不编入；仅 `LWIP && !SYS`（lwIP `NO_SYS=0`）默认 `8` / `4` |
| 设备运行时锁 `device_lock_storage` | 按设备树生成 | 仅 `status!=disabled && 非 direct && 绑定真实驱动` 的节点占槽（`BOARD_DEV_LOCK_COUNT`）；驱动 probe 成功后 `device_lock_bind()` 动态创建 |
| `CONFIG_BUILD_DISASM` | `y` | 反汇编 post-build，可按需关闭 |

### 2.1 锁/信号量静态存储尺寸（按后端实际对象大小）

| 后端 | `MINI_MUTEX_STORAGE_SIZE` | `MINI_SEM_STORAGE_SIZE` | 实测对象大小 |
| :--- | :---: | :---: | :--- |
| bare（单核） | 12 B | 16 B（无 sem 实现） | `mini_mutex` 12 B（AMP `CPU_CORES>1` 时 16 B） |
| mini-os | 64 B | 48 B | `mini_mutex` 64 B / `mini_sem` 48 B |
| RT-Thread | 56 B | 44 B | `mini_mutex` 56 B / `mini_sem` 44 B |
| FreeRTOS | 80 B | 76 B | `mini_mutex` 80 B / `mini_sem` 76 B（ESP-IDF 与 vanilla `StaticSemaphore_t` 均为 72 B） |

> 各后端 `.c` 内均有 `_Static_assert(sizeof(...) <= MINI_*_STORAGE_SIZE)` 兜底；板级 FreeRTOS 若开启 queue sets / trace facility 等会增大 `StaticSemaphore_t` 的选项，用 `-D` 覆盖存储尺寸即可。

---

## 3. 结构体排布优化（当前已落地）

原则：**大对齐数组放最前 / 标量填对齐空隙 / 去掉无语义的强制 cache line 对齐**。

| 结构体 | 优化前 | 优化后 | 节省 | 说明 |
| :--- | ---: | ---: | ---: | :--- |
| `struct fifo_spsc` | 192 B | **12 B** | 180 B/句柄 | `w_ptr`/`r_ptr`/`buf` 的 32/64 字节强制对齐产生 100+ B 空洞；现默认自然对齐 |
| `struct fifo_uni_spsc` | 192 B | **16 B** | 176 B/句柄 | 同上（UART RX、TCP/TLS 收发、USB 网卡队列等） |
| `struct double_buffer_spsc` / `dual_buffer_spsc` | 192 / 320 B | 16 / 24 B（32 位） | ~176 / ~296 B | 同款对齐空洞 |
| `struct hal_uart_bus_host` | 2496 B | **2252 B** | 244 B/实例 | 去掉 `rx_fifo` 对齐空洞与整体 64B 对齐尾部；`rx_buf[2048]` 仍为主体（可用 `-DHAL_UART_RX_RING_SIZE=` 调小） |
| `struct uart_bus_host` | 2560 B | **2272 B** | 288 B/实例 | 同上（bus 容器） |
| `struct hal_adc_private_cfg` | 1792 B | **1568 B** | 224 B/实例 | `bool` 从首位移到大数组之间，消除 31 B 头部空洞与 FIFO 空洞 |
| `struct vfs_dac_priv` | 1536 B | **1248 B** | 288 B/实例 | 标量前移到 32B 对齐 DMA 数组前，去掉尾部 32 B 填充 + FIFO 空洞 |
| `struct vfs_usb_client`（FreeRTOS） | 460 B | **384 B** | 76 B/客户端 | 4 个内嵌锁/信号量缓冲 96→80/76 B，并消除字段空洞 |
| `device_lock_storage`（21 槽） | 336 / 1344 / 1344 / 2016 B | **252 / 1344 / 1176 / 1680 B** | 84 / 0 / 168 / 336 B | 随 `MINI_*_STORAGE_SIZE` 收缩（bare / mini-os / RT-Thread / FreeRTOS） |
| `struct event_bus`（启用时） | 708 B | **~652 B** | ~56 B | 3 个内嵌锁/信号量存储随尺寸收缩 |
| `struct wq_ctrl`（启用时） | 208 B | **188 B** | 20 B | 内嵌 `sem_storage` 收缩 |
| bare `struct mini_queue` | 2304 B | **2080 B** | 224 B/队列 | `buf[2048]` 前置，FIFO 句柄后置；队列池对齐 64→32 |

> `BUFF_SPSC_CACHE_ALIGN` 默认 `0`；若多核平台确需 `w_ptr`/`r_ptr` 独占缓存行防伪共享，编译期 `-DBUFF_SPSC_CACHE_ALIGN=64` 可恢复原 192 B 布局（功能语义不变，仅性能取舍）。
>
> `struct device`（44 B）有 3 B 对齐空洞但位于字段中间，尾部仍需对齐到 4 的倍数，总大小无法下降，保持不变。

---

## 4. 为什么测试固件 BSS 看起来仍然很大

**测试固件 ≠ 库的默认占用**。`test/board/config/*.config` 为覆盖 9 个后端、USB、EventBus、下半部与 lwIP 用例，显式打开了全部可选模块，且内含大量测试夹具静态缓冲；`test/build/fw-*` 的 `bss` 中库代码只占小头。

以最近一次全量构建（结构体优化前）的 FreeRTOS 测试固件 `bss+data = 86,232 B` 为例：

| 组成 | 大小 | 占比 | 代表符号 |
| :--- | ---: | ---: | :--- |
| FreeRTOS 静态堆 | 32,768 B | 38.0% | `ucHeap`（`CONFIG_FREERTOS_HEAP_SIZE`） |
| 测试夹具缓冲与用例静态数据 | 36,694 B | 42.6% | `tx_bufs`/`rx_bufs` 各 6 KB、`uart_hosts` 2.5 KB、`hal_uart_detail::g_host*` 4×2.5 KB、`g_net_rx_frame` 等 |
| 库核心 + 驱动运行时 | 5,174 B | 6.0% | `device_lock_storage`、`client_items`、`adc_dma_pool`、`dac_priv_pool`、`bus`、`s_wq` |
| libc / 其他 | 11,596 B | 13.4% | newlib 静态状态等 |

`net-mini_os` 测试固件（103,697 B）结构类似：`ram_heap` 32,787 B（31.7%）+ `memp_memory_PBUF_POOL_base` 9,731 B（11.6%，`MEM_SIZE=32768` / `PBUF_POOL_SIZE=16` 的测试配置）+ 测试夹具 36 KB（34.8%）。

**真实项目的静态 RAM 构成**（按模板 bare 配置）：

1. 模板 `porting/template/board/config/bare.config` 只生成 **17 个** `CONFIG_*` 宏，不含 lwIP / USB / EventBus / 下半部 / 锁池 / 网络扩展。
2. 未引用的驱动/VFS 模块被 `--gc-sections` 剔除；设备锁只在驱动 probe 成功时创建，未用节点不占锁槽。
3. 保留的固定开销仅：`device` 表（约 44 B × 节点数）、`device_lock_storage`（约 12–80 B × 锁槽数）、系统/日志少量静态对象。
4. 驱动池大小按 **设备树节点数** 生成（`*_VFS_*_COUNT`），测试板 22 个节点全开才会看到多份 uart/adc/dac 池；量产板按实际外设数量收缩。
5. 需要特别关注的两类大缓冲：
   - `hal_uart_bus_host.rx_buf[HAL_UART_RX_RING_SIZE]` 默认 **2048 B × 每个 UART host**，串口数量多时按需 `-DHAL_UART_RX_RING_SIZE=512` 等；
   - RTOS 静态堆（FreeRTOS `ucHeap` / RT-Thread `rtt_heap`，默认 8 KB / 32 KB）——未用满时优先调小它。
6. lwIP 构建：`MEM_SIZE`（默认 16 KB）与 `PBUF_POOL_SIZE × PBUF_POOL_BUFSIZE`（16×592 B）是 RAM 大户，按连接数/包长下调；可选协议与 API 已默认关闭。

---

## 5. 快速排查清单

- `arm-none-eabi-size -A fw.elf` 看 `data`/`bss` 总量；`arm-none-eabi-nm -S --size-sort fw.elf` 按符号找最大块；
- `pahole -H 1 fw.elf`（带 `-g` 构建）检查结构体空洞与对齐浪费；
- 确认 `.config` 中未出现不必要的 `CONFIG_EVENT_BUS=y` / `BH_WORK_QUEUE=y` / `USB_NET=y` / `LWIP_NETCONN=y` 等；
- Kconfig 若需确认默认值是否被旧配置固化，直接检查 `.config` 中是否有显式 `=y` 行。
