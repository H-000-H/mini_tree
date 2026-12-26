# 内存与 Flash 占用（分阶段 × 编译优化等级实测）

> 从最小构建到基础项目、正常项目、大项目的四阶段静态内存基线，覆盖 `-O0` / `-O2` / `Release(-O3)` 三档编译优化等级，并区分 **架构内部占用** 与 **工程外部必须占用**。
> 所有数据均来自本仓库自建的最小应用实测，不引用外部项目。

| 项 | 内容 |
| :--- | :--- |
| **读者** | 估算新项目 RAM/Flash、评审内存预算、选择编译优化等级、定位静态占用大户 |
| **前置** | [architecture.md](architecture.md) · [device_tree_porting.md](device_tree_porting.md) |
| **相关** | [getting_started.md](getting_started.md) · [net.md](net.md) · [design_decisions.md](design_decisions.md) |

---

## 1. 口径与方法

- **度量对象**：独立小应用（无测试框架/夹具），`main()` 只调用 `mini_tree_init()` + 后端启动（大项目阶段另调 `lwip_init()`），链接本仓库 `test/board` 的启动文件与全量强符号 HAL。目标 STM32H743（Cortex-M7，hard-float），`arm-none-eabi-gcc 16.2.0`，newlib-nano + `--gc-sections`，每档/每阶段均清空构建目录重建。
- **指标**：`Flash = text + data`，`RAM = data + bss`（`size` 的 bss 列含 `.severe_fault_log` NOLOAD 故障转储区 176 B）。**ELF 文件大小含调试段，不占目标 Flash/RAM**，仅作参考。
- **归属划分**（按链接 map 的对象来源归类）：
  - **架构内部**：mini-tree 自有代码的静态对象——系统核心/后端胶水、设备表与设备锁、VFS/总线池与驱动私有池、mini-log 缓冲、EventBus/工作队列、按 `DTC_GEN_COUNT_*` 展开的外设池、lwIP 适配层锁池等；可通过 Kconfig / DTS / 尺寸宏调整。
  - **工程外部必须**：不属于 mini-tree，但工程必须预留的静态 RAM——RTOS 内核（静态堆/内核表/空闲任务栈）、第三方协议栈（lwIP）、板级 HAL 与外设 DMA/虚拟外设缓冲、工具链 libc（newlib-nano stdio/reent）。
  - 分类和与 `size` 总值相差的少量字节是链接对齐填充（记作“对齐/余量”）。

### 1.1 编译优化等级定义

| 档位 | 实际编译选项 | 用途 |
| :--- | :--- | :--- |
| **Debug (`-O0`)** | `-O0 -g3` | 完整调试信息、无优化，仅调试期使用 |
| **`-O2`** | `-O2 -g` | 常规优化，保留符号便于排查 |
| **Release (`-O3`)** | `-O3 -DNDEBUG` | 发布构建，关闭断言与调试信息，速度优先 |
| `-Os`（基线） | `-Os -g` | 尺寸优先，作为对照基线一并列出 |

> **关键实测结论 1**：`RAM (data+bss)` 与优化等级**几乎无关**——四阶段各档最大差异仅 28 B（对齐噪声）。静态池/缓冲区的尺寸由宏与设备树决定，优化器不会改变它们。
>
> **关键实测结论 2**：`Flash (text)` 与优化等级**强相关**，且 `-O3` 并不比 `-O2` 省 Flash——激进内联/展开会让代码膨胀。内存受限的 MCU 应优先 `-Os`。

---

## 2. 四阶段定义

| 阶段 | 配置 | 设备树 | 启用的可选组件 |
| :--- | :--- | :--- | :--- |
| **S1 最小构建** | `bare` + `xtask` 协作调度 + `SYSTEM` + mini-log（模板 `bare.config`，17 个 `CONFIG_*`） | 无设备节点（`DEV_ID_COUNT=1` 仅根节点，锁槽 0） | 无 |
| **S2 基础** | 同 S1（同一份配置） | 6 节点 / 5 锁槽：GPIO×2、UART + UART client、TIM | 无 |
| **S3 正常项目** | `FreeRTOS` + `SYSTEM` + mini-log（含 flash 落盘）+ EventBus + 下半部工作队列 + USB Device（虚拟 HAL：HID、CDC×2、NET），50 个 `CONFIG_*` | 22 节点 / 21 锁槽：GPIO、UART、SPI、I2C、ADC、CAN、DAC、TIM、IWDG、RTC、ETH、USB 及其 client | USB、EventBus、BH（无 lwIP） |
| **S4 大项目** | S3 + `lwIP`（NO_SYS=0、TCP/UDP/IPv4/ARP/ICMP、`MEM_SIZE=32768`、`PBUF_POOL_SIZE=16×592`），112 个 `CONFIG_*` | 同 S3（22 节点 / 21 锁槽） | S3 + lwIP + `mutex_pool`/`sem_pool` |

---

## 3. 编译优化等级实测矩阵

### 3.1 Flash (text + data)

| 阶段 | `-O0 -g3` | `-O2 -g` | `Release -O3` | `-Os -g`（基线） | O0/Os 倍率 |
| :--- | ---: | ---: | ---: | ---: | ---: |
| S1 最小 | 29,208 B | 19,672 B | 20,248 B | **17,284 B** | 1.69× |
| S2 基础 | 56,664 B | 35,440 B | 36,192 B | **31,372 B** | 1.81× |
| S3 正常 | 163,184 B | 97,980 B | 105,164 B | **87,156 B** | 1.87× |
| S4 大项目 | 243,476 B | 150,572 B | 168,404 B | **131,128 B** | 1.86× |

- `-O0` 比 `-Os` 平均多占 **约 80% Flash**；`-O2` 比 `-Os` 多 **12–15%**；`-O3` Release 比 `-O2` 还多 **7–28%**（S4 最明显）。
- 若 Flash 紧张，优先 `-Os`；若追求速度且 Flash 充足，用 `-O2`/`-O3` 并按上表预留空间。

### 3.2 RAM (data + bss)

| 阶段 | `-O0 -g3` | `-O2 -g` | `Release -O3` | `-Os -g`（基线） | 档间最大差 |
| :--- | ---: | ---: | ---: | ---: | ---: |
| S1 最小 | 1,508 B | 1,496 B | 1,496 B | 1,492 B | 16 B |
| S2 基础 | 3,352 B | 3,356 B | 3,356 B | 3,344 B | 12 B |
| S3 正常 | 62,260 B | 62,248 B | 62,248 B | 62,232 B | 28 B |
| S4 大项目 | 108,584 B | 108,572 B | 108,572 B | 108,556 B | 28 B |

> 差异来自少量常量/对齐位置变化，可忽略。**RAM 预算只需看一份数据**（下文明细统一用 `-Os -g` 基线）。

### 3.3 ELF 文件体积（仅主机文件，不烧录）

| 阶段 | `-O0 -g3` | `-O2 -g` | `-Os -g` | Release（无 `-g`） |
| :--- | ---: | ---: | ---: | ---: |
| S3 正常 | 1,077,628 B | 1,118,120 B | 1,039,672 B | **324,500 B** |
| S4 大项目 | 1,484,608 B | 1,579,344 B | 1,414,912 B | **446,000 B** |

> 去掉 `-g` 后 ELF 文件缩小 60–70%，但**不影响目标板 Flash/RAM**（调试段不烧录）。发布构建去掉 `-g` 只减小烧录镜像文件与调试泄露面。

---

## 4. 总览（`-Os -g` 基线）

| 阶段 | Flash (text+data) | RAM (data+bss) | 架构内部 | 工程外部必须 | 对齐/余量 |
| :--- | ---: | ---: | ---: | ---: | ---: |
| S1 最小构建 | 17,284 B | **1,492 B** | **1,046 B (70.1%)** | 430 B (28.8%) | 16 B |
| S2 基础 | 31,372 B | **3,344 B** | **2,882 B (86.2%)** | 430 B (12.9%) | 32 B |
| S3 正常项目 | 87,156 B | **62,232 B** | **12,599 B (20.2%)** | 49,512 B (79.6%) | 121 B |
| S4 大项目 | 131,128 B | **108,556 B** | **13,539 B (12.5%)** | 94,869 B (87.4%) | 148 B |

> **结论**：最小/基础阶段 RAM 几乎全是架构内部（mini-log 与调度器为主）；一旦进入 RTOS / lwIP 项目，外部必须占用（RTOS 静态堆、板级 DMA 缓冲、lwIP 内存池）成为主体——S4 中 mini-tree 自身只占 12.5%（约 13.2 KiB），其余 87.4% 是工程必须自己预算的外部开销。

---

## 5. 分阶段明细（`-Os -g`）

### 5.1 S1 最小构建 — RAM 1,492 B

| 占用项 | 归属 | 大小 | 说明 |
| :--- | :--- | ---: | :--- |
| `ring_buf` | 架构内部 | 512 B | mini-log 输出环形缓冲（`MINI_LOG_RING_SIZE`） |
| 故障转储区 `.severe_fault_log` | 架构内部 | 176 B | mini-log Cortex-M 异常现场快照（NOLOAD） |
| `scheduler`（xtask） | 架构内部 | 272 B | 裸机协作调度器任务表/状态 |
| `devices` | 架构内部 | 44 B | 设备表（1 个根节点） |
| 其他小对象 | 架构内部 | 约 42 B | `coop_priv`、`ring`、`mini_log_*` 状态等 |
| newlib-nano 静态状态 | 外部必须 | 422 B | `__sf` 312、`_impure_data` 76、`__sglue` 12 等 libc stdio/reent |
| 板级启动 | 外部必须 | 4 B | `board.c` 启动胶水 |
| 对齐/余量 | — | 16 B | 链接对齐填充 |

### 5.2 S2 基础（bare + GPIO/UART/TIM）— RAM 3,344 B

| 占用项 | 归属 | 大小 | 说明 |
| :--- | :--- | ---: | :--- |
| `uart_hosts` | 架构内部 | 736 B | UART 总线 host 池（1 路，含 `rx_buf` 512 B 收环） |
| `ring_buf` + 故障转储 | 架构内部 | 688 B | mini-log 输出环 512 + 故障转储 176 |
| `tim_priv_pool` | 架构内部 | 480 B | TIM VFS 私有池（1 节点） |
| `devices` | 架构内部 | 264 B | 设备表 6 节点 × 44 B |
| `gpio_priv_pool` | 架构内部 | 176 B | GPIO 2 节点 |
| `device_lock_storage` | 架构内部 | 60 B | 5 个锁槽 × 12 B（bare mutex） |
| 其余 VFS/总线池与控制块 | 架构内部 | 约 292 B | `uart_vfs_pool`/client/host 池、slot 控制结构、`ring` 等 |
| 调度器 `scheduler`（xtask） | 架构内部 | 272 B | 任务表/状态 |
| newlib-nano 静态状态 | 外部必须 | 422 B | 与 S1 相同 |
| 板级启动 | 外部必须 | 4 B | — |
| 对齐/余量 | — | 32 B | — |

> S1 → S2：多 5 个外设节点带来约 1.8 KB 架构内部增量（UART host 收环 + 各驱动/VFS 池）；外部开销几乎不变。

### 5.3 S3 正常项目（FreeRTOS + 全外设 + USB/EventBus/BH）— RAM 62,232 B

**工程外部必须 49,512 B（79.6%）**

| 占用项 | 归属 | 大小 | 说明 |
| :--- | :--- | ---: | :--- |
| FreeRTOS 静态堆 `ucHeap` | 外部必须 | 32,768 B | `CONFIG_FREERTOS_HEAP_SIZE`，任务/队列/锁动态分配来源 |
| FreeRTOS 内核表与空闲任务 | 外部必须 | 约 840 B | `pxReadyTasksLists` 640、`idle_stack` 512、`idle_tcb` 88 等 |
| ETH `tx_bufs` / `rx_bufs` | 外部必须 | 12,288 B | 板级 `hal_eth_stm32h7.c` DMA 描述符缓冲：6×1024 B × 2 |
| 虚拟 USB HAL 缓冲 | 外部必须 | 约 3,190 B | `hal_usb_virtual.c`：`g_net_rx_frame` 1,536、`g_cdc_rx` 1,024、`g_hid_rx` 256、`g_cbs` 192 等 |
| newlib-nano 静态状态 | 外部必须 | 422 B | `__sf` 312、`_impure_data` 76 等 |

**架构内部 12,599 B（20.2%）**

| 占用项 | 大小 | 说明 |
| :--- | ---: | :--- |
| `device_lock_storage` | 1,596 B | 21 锁槽 × 76 B（FreeRTOS 递归互斥锁静态对象，已去掉冗余句柄） |
| `client_items` | 1,504 B | USB VFS 客户端池（CDC×2、HID、ECM） |
| `devices` | 968 B | 22 节点 × 44 B |
| mini-log 相关（`ring_buf`/`ring_flash_buf`/`flash_frame_buf`/`flash_line_buf`/故障转储） | 约 1,466 B | 控制台环 512 + flash 环 512 + 单帧装配 138 + 行缓冲 128 + 故障区 176 |
| `uart_hosts` | 736 B | 1 路 UART host（含 512 B 收环） |
| EventBus `bus` | 648 B | 订阅表/队列/内嵌锁存储（默认关闭，本阶段显式开启） |
| ADC 池 `adc_priv_pool` + `adc_dma_pool` | 992 B | 每 ADC 节点私有对象 576 + DMA 缓冲 416（`DMA_BUFFER_SIZE` 已默认降到 64） |
| `tim_priv_pool` / `dac_priv_pool` | 480 / 480 B | TIM 1 节点、DAC 1 节点 |
| SPI 池 `spi_hosts` + `spi_clients` + 桥 | 约 504 B | 1 host + 1 client + 异步桥 |
| I2C 池 `i2c_hosts` + `i2c_clients` | 约 404 B | 1 host + 1 client |
| `gpio_priv_pool` / `can_hosts` / `can_priv_pool` / `iwdg_priv` | 540 B | 各驱动私有池 |
| 工作队列 `s_wq`（BH） | 188 B | 下半部工作队列（默认关闭，本阶段显式开启） |
| 其他池控制/小对象 | 约 2,075 B | 各 `*_pool_ctrl`、`ctrl_items`、`client_pool`、USB 小缓冲、系统状态等 |

### 5.4 S4 大项目（S3 + lwIP）— RAM 108,556 B

**工程外部必须 94,869 B（87.4%）**

| 占用项 | 归属 | 大小 | 说明 |
| :--- | ---: | ---: | :--- |
| lwIP `ram_heap` | 外部必须 | 32,787 B | `CONFIG_MEM_SIZE=32768` 堆 |
| lwIP `memp_memory_*` 池 | 外部必须 | 约 12,022 B | `PBUF_POOL` 9,731（16×592）、`TCP_PCB` 783、`TCP_SEG` 323、`PBUF`/`TCPIP_MSG_*` 各 259、`SYS_TIMEOUT` 163、`UDP_PCB` 131、`TCP_PCB_LISTEN` 115 |
| lwIP 其他静态（ARP 表、netif 等） | 外部必须 | 约 548 B | `arp_table` 240、`loop_netif` 60 等 |
| FreeRTOS 堆 + 内核表 | 外部必须 | 33,608 B | 同 S3 |
| 板级 ETH DMA + 虚拟 USB HAL 缓冲 | 外部必须 | 15,478 B | 同 S3 |
| newlib-nano 静态状态 | 外部必须 | 422 B | 同 S3 |

**架构内部 13,539 B（12.5%）**

- 同 S3 的 12,599 B；
- 新增 lwIP 适配锁池：`mutex_pool` 640 B（8 槽）、`sem_pool` 304 B（4 槽）+ 控制块，共约 **940 B**（`CONFIG_OS_MUTEX_POOL_SIZE=8` / `OS_SEM_POOL_SIZE=4`，仅 `LWIP && !SYS` 默认开启）。

---

## 6. 架构内部 vs 外部必须：清单与裁剪指引

### 6.1 架构内部（可调，可裁）

| 项 | 默认/实测 | 调整方式 |
| :--- | :--- | :--- |
| 设备表 `devices` | 44 B × 节点数（`DEV_LC_NONE` 32 B / `VFS_LOCK_NONE` 40 B / 双空实现 28 B） | DTS `status = "disabled"` 后节点直接被 dtc-lite 裁剪；或在 Kconfig 切换 `DEV_LC_NONE` / `VFS_LOCK_NONE`（无并发保护，见 §11） |
| 设备锁 `device_lock_storage` | 按后端：bare 12 B（AMP 16 B）/ mini-os 默认 64 B（`FIND_BY_NAME=0, PERMISSION=0, MPU=0`；开按名注册 80 B，再开 `PERMISSION` / `MPU` 最高 100 B）/ RT-Thread 56 B / FreeRTOS 76 B × 锁槽；仅 okay、非 direct 且绑定驱动的节点占槽 | 禁用节点/减少驱动设备；mini-os 可调短 `SEMAPHORE_NAME_LEN` 或关闭 `FIND_BY_NAME`/`PERMISSION`/`MPU`；FreeRTOS 锁已去掉冗余句柄字段；或 Kconfig 选 `VFS_LOCK_NONE` 整块移除（无并发保护，见 §11） |
| 外设 VFS/总线池 | 随 `DTC_GEN_COUNT_*` 缩放；UART host 736 B（收环 512）、ADC 约 992 B/节点、DAC 480 B/节点、USB VFS client 池约 376 B/客户端 | 只保留实际使用的 DTS 节点；大缓冲用 `-D` 调小（`DMA_BUFFER_SIZE`/`DAC_DMA_BUFFER_SIZE` 默认 64、`HAL_UART_RX_RING_SIZE` 默认 512） |
| mini-log | 控制台环 512 + 故障区 176 + flash 落盘约 778（环 512 + 单帧 138 + 行 128 + 帧头） | 关闭 flash 落盘省约 0.6 KB；`MINI_LOG_RING_SIZE` / `MINI_LOG_FLASH_RING_SIZE` 可调小；CRC 默认逐位法（省 1 KB 表） |
| EventBus / 下半部 | S3 中 `bus` 648 + `s_wq` 188，约 0.8 KB | 新项目默认关闭（ESP-IDF 路径同样只有显式 `=y` 才编入） |
| 锁/信号量池 | 非网络 RTOS 默认 0（整块不编入）；仅 `LWIP && !SYS` 默认 8/4（实测 +940 B） | `OS_MUTEX_POOL_SIZE` / `OS_SEM_POOL_SIZE` 可设为 0 或按 tcp_client 实例数调小 |
| 驱动静态缓冲 | ST7789 填充块 512 B/屏（仅 `CLEAR/FILL_RECT` 用，非环形缓冲）；`mini_slot_t` 非 ESP 平台去掉 ESP 专用互斥锁存储 | `ST7789_BLOCK_BUF_SIZE` 等 |
| 裸机调度器 xtask | `scheduler` 272 B | `XTASK_*` 配置 |

### 6.2 工程外部必须（库外预算，按项目核定）

| 项 | 说明 / 本仓实测参考 |
| :--- | :--- |
| RTOS 内核 | FreeRTOS 静态堆 32 KB（`FREERTOS_HEAP_SIZE`）+ 内核表/idle 栈约 0.8 KB；RT-Thread 堆默认 8 KB；任务栈、队列、信号量都从堆/静态池出 |
| lwIP | `MEM_SIZE` 默认 16 KB（本仓大项目用 32 KB）、`PBUF_POOL_SIZE×PBUF_POOL_BUFSIZE`（16×592=9.7 KB）、`MEMP_NUM_*`、TCP 窗口/收发缓冲；S4 合计约 45 KB 静态 RAM |
| 板级 HAL / 外设 DMA | 本仓测试板 ETH `tx_bufs`/`rx_bufs` 12 KB、虚拟 USB HAL 缓冲约 3.2 KB；板级缓冲按各自 DTS 节点数与 `-D` 尺寸宏核定 |
| 工具链 libc | newlib-nano `__sf`/`_impure_data` 等约 422 B（随 printf/stdio 使用固定存在） |
| 链接对齐填充 | 各段对齐与填充，通常 <0.2% |

---

## 7. 快速核查命令

```sh
# 段总量（Flash=text+data，RAM=data+bss）
arm-none-eabi-size -A fw.elf
# 最大静态 RAM 符号
arm-none-eabi-nm -S --size-sort fw.elf | tail -40
# 带 map 链接以区分对象来源（libmini_tree / freertos / lwip / board / libc）
#   链接选项加 -Wl,-Map=fw.map
# 结构体空洞（-g 构建）
pahole -H 1 fw.elf
# 对比不同优化等级时，务必只比 text/data/bss，不要比 ELF 文件大小
```

> Kconfig 默认值不是“生成默认全开”：`EVENT_BUS` / `BH_WORK_QUEUE` / `USB` 默认关，仅显式 `CONFIG_*=y` 才编入；lwIP 可选协议（DHCP/DNS/Netconn/Socket/分片/回调等）默认关；`OS_MUTEX_POOL_SIZE` / `OS_SEM_POOL_SIZE` 非网络默认 0。核对旧 `.config` 是否还固化着旧的 `=y` 行，再判断占用。


---

## 8. ESP32-S3（ESP-IDF v6.1）三阶段实测

> 基于 `v1.4.6.3` / `1.4.6~3` 版本在 `/tmp/esp32s3_minitree_test` 独立工程中实测（Xtensa LX7，内置 `DIRAM 341,760 B` + `IRAM 16,384 B`，ESP-IDF `v6.1`，`xtensa-esp32s3-elf-gcc 15.2.0`，`-Os`，FreeRTOS 后端 + `porting/examples/esp_idf/` HAL）。

### 8.1 ESP-IDF v6.1 接入要点

1. **`sdkconfig.defaults` 显式指定 `CONFIG_OS_FREERTOS=y`**：避免 `sdkconfig.h` 默认生成 `CONFIG_OS_BARE=1` 导致 `mini_backend_freertos.c` 条件编译冲突。
2. **静态锁存储尺寸覆盖**：ESP-IDF v6.1 SMP FreeRTOS 下 `StaticSemaphore_t` 大于默认 `76 B`，工程侧按 `core/include/mini_backend.h` 说明通过编译宏覆盖：
   `add_compile_definitions(MINI_MUTEX_STORAGE_SIZE=128U MINI_SEM_STORAGE_SIZE=128U)`
3. **GPIO 中断使能符号**：`hal/gpio/hal_gpio.c` 在 `ESP_PLATFORM` 下关闭 weak 桩，`board_hal` 中的 `hal_gpio_esp.c` 需提供 `hal_gpio_irq_enable()` 实现。

### 8.2 三阶段配置与整机镜像占用（`idf.py size`）

- **Stage 1（最小构建）**：空工程仅调用 `mini_tree_init()`（仅 `cpu@0` + `chosen`，`BH_WORK_QUEUE=n`、`EVENT_BUS=n`）。
- **Stage 2（标准多外设构建）**：31 个 DTS 节点 + 11 个外设驱动（`w25qxx`、`at24c02`、`mpu6050`、`sht30`、`ssd1306`、`bh1750`、`ads1115`、`ina219`、`pcf8574`、`relay`、`buzzer`）+ `gpio` / `uart` / `spi` / `i2c` / `tim` + `BH_WORK_QUEUE=y` + `EVENT_BUS=y`。
- **Stage 3（压满构建）**：在 Stage 2 基础上叠加 `268,288 B` 上层业务静态缓冲区（QVGA RGB565 显存 `153,600 B` + 遥测历史环 `65,536 B` + I2S PCM 缓冲 `32,768 B` + OTA 缓存 `16,384 B`）。

| 指标 | Stage 1（最小） | Stage 2（多外设） | Stage 3（压满） |
| :--- | ---: | ---: | ---: |
| **Total image size** | **163,512 B** | **298,800 B** | **298,860 B** |
| **Flash Code (`.text`)** | 67,024 B | 154,380 B | 154,440 B |
| **Flash Data (`.rodata` + `.appdesc` + `.tdata`)** | 39,744 B | 71,960 B | 71,960 B |
| **DIRAM 占用（总 `341,760 B`）** | **43,636 B (12.77%)** | **71,960 B (21.06%)** | **340,248 B (99.56%)** |
| └─ DIRAM `.text` / `.data` / `.bss` | 27,863 / 12,461 / 3,312 B | 43,095 / 12,945 / 15,920 B | 43,095 / 12,945 / 284,208 B |
| **DIRAM 剩余** | 298,124 B | 269,800 B | **1,512 B** |
| **IRAM（总 `16,384 B`）** | 16,384 B (100.0%) | 16,384 B (100.0%) | 16,384 B (100.0%) |

### 8.3 `mini-tree` 及核心组件拆解（`esp_idf_size --archives`）

| 归档库 | 阶段 | 总贡献 (B) | DIRAM (B) | Flash Code (B) | Flash Data (B) | IRAM (B) |
| :--- | :--- | ---: | ---: | ---: | ---: | ---: |
| **`libmini_tree.a`** | **Stage 1（最小）** | **5,797** | **673**（`.bss 657 + .data 16`） | **4,909** | **215** | 0 |
| **`libmini_tree.a`** | **Stage 2 / 3** | **44,341** | **10,862**（`.bss 10,846 + .data 16`） | **28,201** | **5,278** | 0 |
| `libboard_hal.a` | Stage 1（最小） | 13 | 0 | 13 | 0 | 0 |
| `libboard_hal.a` | Stage 2 / 3 | 8,141 | 2,104 | 6,037 | 0 | 0 |
| `libfreertos.a` | Stage 1（最小） | 17,484 | 8,651 | 7,262 | 1,243 | 328 |
| `libfreertos.a` | Stage 2 / 3 | 18,709 | 8,835 | 8,094 | 1,440 | 340 |
| `libmain.a` | Stage 1 / Stage 2 / Stage 3 | 8 / 141 / 268,491 | 0 / 0 / 268,288 | 8 / 85 / 147 | 0 / 56 / 56 | 0 |

---

## 9. STM32F103C8T6（`test/test2-mem-test`）多配置与满额压测

> 目标 `STM32F103C8T6`（Cortex-M3，无 FPU，`64 KB Flash / 20 KB RAM`，`MinSizeRel / -Os`），运行 4 个 C++ `xtask` 协作协程任务（`LedThread`、`SensorThread`、`DisplayThread`、`ConsoleThread`）、`bh_work_queue` 与 `mini-log`（`2048 B` 环）。

### 9.1 阶段对比与段占用（`arm-none-eabi-size -A`）

| 阶段 | DTS / 驱动 | Flash (text+data) | Flash 占比 (`65,536 B`) | RAM (data+bss+heap/stack) | RAM 占比 (`20,480 B`) |
| :--- | :--- | ---: | ---: | ---: | ---: |
| **F103 基础业务** | 22 节点 / 6 驱动（含 `iwdg0`） | 59,960 B | 91.49% | 11,048 B | 53.95% |
| **F103 RAM 压测** | 22 节点 / 6 驱动 + 上层 RAM 缓冲 | 60,216 B | 91.88% | 20,272 B | 98.98% |
| **F103 双满额（Flash + RAM）** | **32 节点 / 11 驱动** + 上层 RAM 缓冲 | **60,668 B** | **92.57%** | **20,344 B** | **99.34%** |

**32 节点 / 11 驱动满额段明细**：
- **FLASH（`60,668 B`，余 `4,868 B`）**：`.isr_vector` `304 B` + `.ARM.exidx` `8 B` + `.text` `60,140 B` + `.init_array` `104 B` + `.fini_array` `4 B` + `.data` `108 B`
- **RAM（`20,344 B`，余 `136 B`）**：`.data` `108 B` + `.bss` `16,140 B` + `._user_heap_stack` `4,096 B`

### 9.2 满额活跃设备与上层缓冲清单

- **11 个活跃外设驱动（32 个 DTS 节点）**：`w25qxx`（`nor0`，SPI1）、`at24c02`（`eeprom0`，I2C1 `0x50`）、`mpu6050`（`imu0`，I2C1 `0x68`）、`sht30`（`env0`，I2C1 `0x44`）、`ssd1306`（`oled0`，I2C1 `0x3C`）、`bh1750`（`lux0`，I2C1 `0x23`）、`ads1115`（`extadc0`，I2C1 `0x48`）、`ina219`（`pwr0`，I2C1 `0x40`）、`pcf8574`（`ioext0`，I2C1 `0x20`）、`buzzer`（`buz0`，`GPIOC 14`）、`relay`（`relay0`，`led0`），另含 `usart1`（`console`）、`tim2`（`tim0`）与 `iwdg0`。
- **上层与运行时 RAM 缓冲**：`TelemetryBus` 历史环（`256 × 16 B = 4,096 B`）、OLED `128×64` 双帧缓冲（`2,048 B`）、`mini-log` 环形缓冲（`2,048 B`）、SPI NOR 扇区缓存（`256 B`）、UART 帧缓冲（`256 B`）。

### 9.3 分层静态占用拆解（`build_os/f103_app_test.map`）

| 模块 / 层 | Flash (B) | 说明 |
| :--- | ---: | :--- |
| `board_hal/` | 12,383 | ST LL 硬件适配层 |
| `app/` + `startup_it.c` | 10,639 | 中断向量表、4 个 C++ 协程线程与业务服务类 |
| `vfs/` | 8,084 | `gpio`、`uart`、`spi`、`i2c`、`tim`、`iwdg` |
| `drivers/` | 8,068 | 11 个外设驱动 |
| `dts-gen` | 4,299 | 生成的 `board_probe.c` + `board_devtable.c`（32 节点） |
| `toolchain` | 3,678 | `newlib-nano` / `libgcc` |
| `bus/` | 3,616 | `spi`、`i2c`、`uart` 总线核心与收发缓冲 |
| `board/` | 2,844 | 设备/驱动注册表与生命周期管理 |
| `stm32f1_periph/` | 2,201 | ST CMSIS + LL 库 |
| `mini-log/` | 1,530 | `2048 B` 环形缓冲 + 格式化器 + 端口胶水 |
| `xtask/` | 1,202 | 协作式调度器与 `x_sem_t` |
| `bh/` | 928 | 下半部 `work_queue` |
| `algorithm/` | 382 | 环形/双缓冲原语 |
| `core/` | 344 | 裸机后端、tick 与槽位工具 |
| `system/` | 290 | `mini_tree_init()`、`mini_tree_start_with_schedule()` |
| `arch/` + `hal/` | 82 | Cortex-M3 胶水与核心 HAL |

### 9.4 Renode 仿真验证

仿真时按 `test/test2-mem-test/README.md` 约定将 `iwdg0` 设为 `disabled`（Renode `stm32f103.repl` 未仿真 `RCC:CSR LSIRDY`），`renode/stm32f103_test.repl` 挂载全部 8 路 I2C `EchoI2CDevice`（`0x50`、`0x68`、`0x44`、`0x3C`、`0x23`、`0x48`、`0x40`、`0x20`），`usart1` 输出：

```text
!*[app] services started[telemetry] seq=1 T=0.00C avg=0.00C RH=0.00% lux=0 adc=0 V=0mV io=0x00 relay=0
```

---

## 10. STM32F407ZGT6 横向实测：`mini-os` vs `mini-tree + RT-Thread` vs 100% 原生 `RT-Thread`（含 LVGL UI + OTA）

> 在相同业务载荷（`LVGL UI` 多页面 + `ST7789` + `mbedTLS` + Flash OTA + `led`/`button`/`uart` 通信 + 命令行）与 `-Os` 优化下，于 `/tmp` 独立工程中对三种形态直接编译链接并解析 `.map` 对比：
> 1. **`mini-tree + mini-os`**（`/tmp/f407_minios_test/build_os`，Cortex-M4F，`MinSizeRel` `-Os`）
> 2. **`mini-tree + RT-Thread`（经 OSAL 后端接入）**（`/tmp/f407_rtt_test/build_rtt`，接入本地 `rt-thread` 内核，应用层改用原生 `rt_thread_*` API）
> 3. **100% 原生 `RT-Thread`**（`/tmp/f407_native_rtt`，零 `mini-tree` / `mini-os` / `mini-ota`，直接基于 `stm32f407-atk-explorer` BSP + `scons -Os` + 原生内核 + `components/drivers` + `FinSH/MSH` + `HAL_Drivers`，已关闭不使用的 DFS/lwIP/POSIX/Netdev）

### 10.1 整包 ELF 占用总览（STM32F407ZGT6, 1 MB Flash / 128 KB RAM）

| 对比方案 | FLASH 总计 | Flash 占比 | 静态 RAM (`.data + .bss`) | 链接脚本含栈/堆 RAM | 说明 |
|---|---:|---:|---:|---:|---|
| **`mini-tree + mini-os`（无 OTA 裁剪态）** | `491,280 B` | `46.85%` | `50,396 B` | `55,008 B` (`41.97%`) | OTA 未拉起、`mbedTLS` 被 `--gc-sections` 裁剪 |
| **`mini-tree + mini-os`（全量含 OTA）** | **`506,452 B`** | **`48.30%`** | **`61,284 B`** | **`65,896 B` (`50.27%`)** | 完整 `mini-ota` + `mbedTLS` + UI + 全业务 |
| **`mini-tree + RT-Thread`（OSAL 接入）** | **`510,952 B`** | **`48.73%`** | **`69,748 B`** | **`74,368 B` (`56.74%`)** | 含 `mini_backend_rtthread.c` 静态 `rtt_heap` `8,192 B` |
| **100% 原生 `RT-Thread`（全套原生）** | **`547,068 B`** | **`52.17%`** | **`50,132 B`** | *`link.lds` 不计栈/堆* | 启动时从堆动态分配 `main 2K + tshell 4K + sys_work 2K` 等栈 |

### 10.2 按模块 `.map` 精确拆解对比（全量含 OTA + LVGL UI）

| 模块分类 | `mini-tree + mini-os` (Flash / RAM) | `mini-tree + RT-Thread` (Flash / RAM) | 100% 原生 `RT-Thread` (Flash / RAM) |
|---|---:|---:|---:|
| **OS 内核 / OSAL 后端** | `mini-os`: `6,914 B` / `634 B` | `rtthread_kernel`: `9,086 B` / `9,270 B` *(含 `8,192 B` 堆)* | `rtt_kernel`: `31,393 B` / `2,082 B` |
| **中间件 / 设备框架 / Shell** | `mini-tree`: `23,711 B` / `8,167 B` | `mini-tree`: `23,741 B` / `8,019 B` | `rtt_dev_framework` (`8,030 B` / `92 B`) + `rtt_finsh_msh` (`6,168 B` / `269 B`) |
| **板级驱动 + ST HAL** | `15,104 B` / `3,140 B` | `15,104 B` / `3,140 B` | `rtt_hal_drivers` + `stm32_hal_board`: `15,154 B` / `1,376 B` |
| **`mini-ota` + `mbedtls`** | `12,329 B` / `10,858 B` | `12,329 B` / `10,858 B` | `mbedtls`: `5,704 B` / `8,748 B` |
| **`lvgl_lib` + `app_ui_screens`** | `422,909 B` / `33,488 B` | `422,921 B` / `33,488 B` | `418,887 B` / `33,488 B` |
| **应用业务 (`main` / `cmd` / `led` / `btn` / `comm` / `ota`)** | `22,087 B` / `4,065 B` | `22,535 B` / `4,065 B` | `1,161 B` / `1,542 B` *(业务已由 FinSH/原生接口承接)* |
| **工具链 (`newlib` / `libgcc`)** | `2,204 B` / `847 B` | `4,088 B` / `847 B` | `59,595 B` / `1,488 B` *(未加 `--specs=nano.specs`)* |
| **对齐填充 / 预留栈堆** | `320 B` / `4,697 B` | `335 B` / `4,673 B` | `432 B` / `23 B` |

### 10.3 对比结论

1. **大资源 + LVGL UI 场景下整包差距有限**：`LVGL + UI 页面 + mbedTLS` 本身占据 **~430 KB Flash、~42 KB RAM**；因此 F407 整包下 `mini-tree + mini-os`（`506.5 KB`）与 100% 原生 `RT-Thread`（`547.1 KB`）处于同一量级。
2. **纯底座（「OS + 驱动框架 + HAL」，不含 UI/mbedTLS/工具链）对比**：
   - **`mini-tree + mini-os` 底座**：**`45,729 B` Flash / `11,941 B` 静态 RAM**（其中当年早期单核最简 `mini-os` 内核为 `6,914 B` Flash / `634 B` 静态 RAM；当前演进至 O(1) 23 级分箱分配器与多核 SMP 后的最新单核/多核分项基线见下文 §12）；
   - **100% 原生 `RT-Thread` 底座**：**`60,745 B` Flash / `3,819 B` 静态 RAM**（Flash 多 **`15,016 B`**，主要来自完整内核 `31.4 KB` + 设备框架 `8.0 KB` + FinSH `6.2 KB`）。
3. **静态 vs 动态 RAM 账面差异**：`mini-tree` 将 `uart_hosts`、`mini-log` 环、设备锁槽等缓冲显式静态分配在 `.bss` 中，编译期即可精确看到 RAM 上限；原生 `RT-Thread` 的 `tshell`（`4 KB`）、`sys_work`（`2 KB`）、`main`（`2 KB`）等线程栈及设备对象在启动时从堆动态申请，`.bss` 账面更小，但上电后实际消耗的 SRAM 与 `mini-tree` 相近（均约 `12 KB` 底座开销）。
4. **跨后端切换代价**：在同套工程中仅把 OS 从 `mini-os` 切到 `RT-Thread`（未改上层架构），Flash 仅增加 `4,500 B`，RAM 差异几乎完全来自 `mini_backend_rtthread.c` 默认预留的 `RTT_HEAP_SIZE = 8,192 B` 静态堆。

---

## 11. `lc` 与 `vfs` 锁空实现分支（Kconfig 最小化裁剪实测）

> 在 `Kconfig.mini_tree` 的 `Runtime Capacity` 菜单下提供两组可选空实现分支（默认均保持完整保护）：
> - `DEV_LC_NONE`（默认 `DEV_LC_ATOMIC`）：移除 `struct device::lc` 成员，`dev_lc_*` 全部内联为空操作（`dev_lifecycle.c` 零代码生成），所有设备共享 1 B 占位对象。
> - `VFS_LOCK_NONE`（默认 `VFS_LOCK_MUTEX`）：移除 `struct device::lock`、`device_lock_storage` 及 `vfs-usb.c` 的 `rx_lock`/`tx_lock`（保留事件信号量 `rx_sem`/`tx_sem`），`device_lock*` 全部内联为空操作。
> - **注意**：走空实现分支不提供任何并发互斥或卸载排空保护，仅用于确认无并发竞争的资源受限场景。

### 11.1 ARM Cortex-M4（`-mcpu=cortex-m4 -mthumb -Os`）实测对比

度量配置：`mt-mini_os` 生成头（22 个设备节点 / 21 个锁槽 / 4 个 USB client，`MINI_MUTEX_STORAGE_SIZE=64 B`）。

| 目标对象 / 结构体 | 默认（`ATOMIC` + `MUTEX`） | 仅 `DEV_LC_NONE` | 仅 `VFS_LOCK_NONE` | 双空实现（`NONE` + `NONE`） | 双空实现收益 |
| :--- | ---: | ---: | ---: | ---: | ---: |
| `sizeof(struct dev_lifecycle)` | 12 B | 1 B | 12 B | **1 B** | -11 B（共享 1 B 占位） |
| `sizeof(struct device)` | 44 B | 32 B | 40 B | **28 B** | **-16 B / 节点** |
| `board_device.o`（text / bss） | 2,398 / 2,312 B | 2,302 / 2,049 B | 1,898 / 880 B | **1,814 / 617 B** | **-584 / -1,695 B** |
| `dev_lifecycle.o`（text / bss） | 550 / 0 B | 0 / 0 B | 550 / 0 B | **0 / 0 B** | **-550 / 0 B** |
| `vfs-usb.o`（text / bss） | 3,141 / 1,296 B | 3,057 / 1,296 B | 2,909 / 752 B | **2,777 / 752 B** | **-364 / -544 B** |
| **三文件合计（text / bss）** | **6,089 / 3,608 B** | 5,359 / 3,345 B | 5,357 / 1,632 B | **4,591 / 1,369 B** | **-1,498 / -2,239 B** |

> 说明：`vfs-usb.o` 在四档下均含 `data = 4 B`。单核非抢占裸机（`CONFIG_OS_BARE && !CONFIG_XTASK_PREEMPT`）原本已自动省略 `VFS` 锁，再叠加 `DEV_LC_NONE` 可继续省去每个设备节点 12 B 与 `dev_lifecycle.o` 550 B 代码。

---

## 12. `mini-os` 单核（UP）与多核（SMP）内核占用实测更新

> 随着 `mini-os` 引入 **SMP 多核调度**（每核独立队列/时间轮 + IPI + 层级分片自旋锁）、**Per-Core 无锁 Workqueue**、**权限白名单与硬件 MPU 沙箱**、**O(1) 23 级分箱内存分配器（`bin_bitmap` + 尾标合并）** 及 **Event O(popcount) 引用计数**，早年单核最简态（`6,914 B` / `634 B`）已不能代表当前多配置内存占用。
> 以下为当前 `arm-none-eabi-gcc 16.2.0`（`-Os -ffunction-sections -fdata-sections --specs=nano.specs -nostartfiles`）下，独立编译并经 `--gc-sections` 裁剪后的**全特性启用固件**实测数据（内核堆仍位于链接脚本区，**不计入 `.bss`**，完整分模块明细见 [mini-os.md](../../lib/mini-os/docs/mini-os.md) §9）：

| 构建配置 | 归档 `libmini-os.a` (`text / data / bss`) | 全活跃固件 (`text / data / bss`) | Flash / 静态 RAM | 对比单核/前代主要变化 |
| :--- | :--- | :--- | :--- | :--- |
| `M0 UP` 最简核心（`TICK_WHEEL_OPT=0`，无可选模块） | `12199 / 8 / 958` | `6964 / 8 / 960` | `6,972 B / 968 B` | 23 级分箱 `s_system_memory` 占 `264 B`（+180 B） |
| `M0 UP` 默认核心（`TICK_WHEEL_OPT=1`，无可选模块） | `12987 / 8 / 1086` | `7676 / 8 / 1088` | `7,684 B / 1,096 B` | 含 31 槽质数时间轮 cache |
| `M3 UP` 全特性（`MPU=0`，开 Timer/Event/IPC/WQ） | `31811 / 32 / 2641` | `21240 / 32 / 2668` | `21,272 B / 2,700 B` | 软定时器服务线程与轮占 `timer.c` `.bss 1,409 B` |
| `M4F UP` 全特性 + `MPU` | `36605 / 40 / 2794` | `25668 / 40 / 2824` | `25,708 B / 2,864 B` | 硬件 MPU + `.mini_os_syscalls` SVC 门约增 `4.4 KB` Flash |
| `M7 UP` 最简核心（可选模块关） | `12681 / 12 / 1086` | `7544 / 12 / 1088` | `7,556 B / 1,100 B` | 与 M0 默认同级 RAM，含 M7 Cache/FPU port |
| `M7 UP` 全特性 + `MPU` | `37011 / 40 / 2794` | `26080 / 40 / 2824` | `26,120 B / 2,864 B` | QEMU 内核验证套件配置 |
| `M7 SMP` 2 核最简核心（可选模块关） | `16747 / 12 / 2186` | `10676 / 12 / 2104` | `10,688 B / 2,116 B` | 较 `M7 UP` 最简增 **`+3,132 B Flash / +1,016 B RAM`** |
| `M7 SMP` 2 核全特性 + `MPU`（硬件一致） | `42799 / 40 / 4119` | `30576 / 40 / 4128` | `30,616 B / 4,168 B` | 较 `M7 UP Full` 增 **`+4,496 B Flash / +1,304 B RAM`** |
| `M7 SMP` 4 核全特性 + `MPU`（硬件一致） | `42759 / 40 / 5913` | `30508 / 40 / 5912` | `30,548 B / 5,952 B` | 2→4 核多 **`+1,784 B RAM`**（约 `~892 B/核`），Flash 不增 |
| `M7 SMP` 4 核全特性 + `MPU`（`SMP_CACHE_COHERENT=0`） | `43047 / 40 / 5913` | `30728 / 40 / 5912` | `30,768 B / 5,952 B` | 显式跨核 M7 D-Cache 维护增 `+220 B` Flash / `0 B` RAM |

### 关键结构与配额影响速查
- **内存分配器描述符（`mini_os_memory_t`）**：从地址链表升级为 O(1) 23 级分箱后，单池头/全局 `s_system_memory` 为 **`264 B`（UP）/ `280 B`（SMP）**（较前代 `+180 B`）；开启 `OS_BARE_MINI_OS_MEM` 时裸机也会引入该 `264 B` 全局头。
- **单核 vs SMP 核心调度状态**：`g_cpu_sched[c]` 单核元素 **`652 B`（最简）/ `688 B`（全特性）**；每增加 1 颗 SMP 核心固定增加 `g_cpu_sched`（`688 B`）+ 工作队列 `s_wq`（`172 B`）+ 调度自旋锁/IPI 槽位共约 **`~892 B` `.bss`**。
- **同步与 IPC 实例尺寸（堆或静态存储估算）**：
  - `mini_os_thread_t`（TCB）：最简 **`156 B`（UP）/ `172 B`（SMP）**；全特性含 MPU **`368 B`（UP）/ `380 B`（SMP）**。
  - `mini_os_event_t`：**`96 B`**（含用于 O(popcount) 位图退订的 `uint16_t bit_refs[32]` `+64 B`）。
  - `mini_os_mutex_t` / `mini_os_semaphore_t`：默认 `64 B / 48 B`；开 `FIND_BY_NAME` 为 `80 B / 56 B`；全开 `PERMISSION` + `MPU` + `FIND_BY_NAME` 为 **`100 B / 64 B`**（`core/include/mini_backend.h` 已按三层宏精确适配）。
