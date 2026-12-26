# test/ —— mini-tree 集成测试工程

独立工程：只编测试自己的板级与用例，链接 mini-tree 已经构建好的静态库。
头文件路径 / `CONFIG_*` 宏 / 库路径都由库导出的 `mini_tree-usage.cmake` 提供，
本工程不手抄任何 `-I`。

目标平台 STM32H743（Cortex-M7），跑在 Renode 上。

## 依赖

```sh
arm-none-eabi-gcc / g++      # 交叉工具链
cmake >= 3.22
python3 + kconfiglib         # 库构建期生成 config.h（tools/kconfig/_vendor 已内置）
$HOME/tools/renode/renode    # 或用 RENODE=/path/to/renode 指定
```

```sh
cd test
./run.sh                    # bare 后端，全部用例
./run.sh --os freertos      # 换后端：bare / freertos / mini_os / rtthread / net 系列
./run.sh --os net-freertos   # RTOS + lwIP（NO_SYS=0），默认模拟时长足够
```

实测结果（默认 `--sim 45`，固件带 `-g`）
| 后端 | 模式 | 结果 |
|---|---|---|
| bare | NO_SYS=1 | 931 pass / 0 fail |
| bare-preempt | NO_SYS=1 | 885 / 0 |
| freertos | — | 881 / 0 |
| rtthread | — | 881 / 0 |
| mini_os | — | 880 / 0 |
| net (lwIP loopback) | NO_SYS=1 | 962 / 0 |
| net-freertos | NO_SYS=0 | 912 / 0 |
| net-rtthread | NO_SYS=0 | 912 / 0 |
| net-mini_os | NO_SYS=0 | 911 / 0 |

> 测试配置已启用 `CONFIG_USB=y`（`CONFIG_USB_TINYUSB` 关闭，使用 `test/board/src/hal_usb_virtual.c`
> 虚拟 USB Device HAL），设备树共 22 个设备节点；VFS 09 与 net-api 18 覆盖 USB CDC/HID/NET 与 usbethif。
> 重新验证前请清掉 `test/build/mt-*` / `fw-*`（曾出现旧 `mini-os` 目标文件未随配置头重编，误报架构不匹配）。

> net 系列配置（`net-freertos` / `net-rtthread` / `net-mini_os`）在 `board/config/` 下，
> 开启 `CONFIG_LWIP=y` 且保持 `CONFIG_SYS` 未选（NO_SYS=0）。线程模型与加锁顺序见
> [../../net/README.md](../net/README.md)。

## run.sh 每条命令/选项作用

| 用法 | 作用 |
|---|---|
| `./run.sh` | 全量：建库 → 建固件 → Renode 跑 → 打失败项和 `RESULT` |
| `./run.sh 12` | 只跑编号 12（`backend-task`） |
| `./run.sh 01-03` | 区间（含两端） |
| `./run.sh hal` | 按组：`hal` / `vfs` / `runtime` / `all` |
| `./run.sh vfs-core` | 按 tag 精确匹配 |
| `./run.sh 11` | IWDG 复位用例，**只能显式点名**（默认全量会跳过） |
| `--os NAME` | 选后端；决定 `board/config/NAME.config` 和 `build/mt-NAME` |
| `--list` | 从 `cases/<group>/*.cc` 抓 `id/tag/title` 打清单（不构建不运行） |
| `--no-build` | 跳过编译，直接跑已有 `build/fw-<后端>/mini_tree_test.elf`；注意筛选器是编译期烘进去的，改了要重建 |
| `-j N` | 并行编译线程数 |
| `--timeout S` | 单次运行墙钟上限（默认 180） |
| `--sim S` | Renode 模拟时长（默认 45） |
| `--log FILE` | 串口日志路径（默认 `/tmp/mini_tree_<后端>.log`） |
| `-q`, `--quiet` | 不刷进度行，只打失败项和汇总 |
| `-h`, `--help` | 帮助 |

环境变量：`RENODE` / `RUN_TIMEOUT` / `SIM_SECONDS` / `LOG` / `NO_COLOR`。

退出码：`0` 全过 · `1` 有失败 · `2` 参数或构建错 · `3` 运行超时 / 没拿到 `RESULT`。

## 手动复现（等同 run.sh 做的两步 + 一条 Renode）

### 1. 构建 mini-tree 静态库（每个后端一份）

```sh
cd <repo-root>
cmake -S . -B test/build/mt-bare \
      -DCMAKE_C_COMPILER=arm-none-eabi-gcc \
      -DCMAKE_ASM_COMPILER=arm-none-eabi-gcc \
      -DCMAKE_TRY_COMPILE_TARGET_TYPE=STATIC_LIBRARY \
      -DKCONFIG_DOT=$PWD/test/board/config/bare.config \
      -DMINI_TREE_BOARD_PORT=$PWD/test/board_port.cmake \
      -DCMAKE_C_FLAGS="-mcpu=cortex-m7 -mthumb -mfloat-abi=hard -mfpu=fpv5-d16 -Os -g" \
      -DCMAKE_ASM_FLAGS="-mcpu=cortex-m7 -mthumb -mfloat-abi=hard -mfpu=fpv5-d16"
cmake --build test/build/mt-bare --target mini_tree -j
```

产物：`test/build/mt-bare/libmini_tree.a` + `mini_tree-usage.cmake`（后者是库导出的
include 目录、`CONFIG_*` 宏、库路径，构建固件时会 `include()` 它）。

换后端只改两处：`-DKCONFIG_DOT=.../<freertos|mini_os|rtthread>.config`，
输出目录换成 `build/mt-<后端>`。

### 2. 构建测试固件

```sh
cd <repo-root>
cmake -S test -B test/build/fw-bare \
      -DMT_BUILD=$PWD/test/build/mt-bare \
      -DTEST_BACKEND=bare \
      -DTEST_FILTER=""            # 空=默认全量；也可写 hal / 13 / 01-07
cmake --build test/build/fw-bare -j
```

产物：`test/build/fw-bare/mini_tree_test.elf`。
链接脚本 `test/board/linker/stm32h743.ld`。

### 3. 在 Renode 里跑

```sh
cd <repo-root>/test
~/tools/renode/renode --disable-gui -P -1 --plain \
  -e 'mach create "m"' \
  -e "machine LoadPlatformDescription @$PWD/board/renode/stm32h743.repl" \
  -e "usart1 CreateFileBackend @/tmp/mini_tree_bare.log" \
  -e 'emulation CreateCANHub "hub"' \
  -e 'connector Connect fdcan1 hub' \
  -e 'connector Connect fdcan2 hub' \
  -e 'emulation CreateUARTHub "uartHub"' \
  -e 'connector Connect sysbus.usart2 uartHub' \
  -e 'connector Connect sysbus.usart3 uartHub' \
  -e 'emulation CreateSwitch "ethSwitch"' \
  -e 'connector Connect ethernet ethSwitch' \
  -e 'emulation CreateNetworkServer "ethHost" "192.168.100.100"' \
  -e 'connector Connect ethHost ethSwitch' \
  -e 'sysbus.spi4.spiClient EnqueueValue 0xA5' \
  -e 'sysbus.spi4.spiClient EnqueueValue 0x5A' \
  -e 'sysbus.spi4.spiClient EnqueueValue 0x3C' \
  -e 'sysbus.spi4.spiClient EnqueueValue 0x99' \
  -e "sysbus LoadELF @$PWD/build/fw-bare/mini_tree_test.elf" \
  -e 'start' -e 'sleep 8' -e 'quit'

sed 's/\r//' /tmp/mini_tree_bare.log | grep -E 'FAIL|RESULT'
```

几个 `-e` 不是摆设：`EnqueueValue` 那 4 个字节是 Phase 03 的 SPI 主从交换数据；
`CreateCANHub` + 两条 `connector` 是 Phase 06 的双节点互通；两个 UART hub 是
Phase 02 的双节点互收。

## host 侧协议联调（test/net-host）

Renode 平台没有以太网模型，`net/port` 的真实网络行为改在 host 侧验证：把这些模块编到 Linux，走真实网卡或 TAP，与 Python 对端收发。

```bash
cd test/net-host
sudo ./run.sh "" tcp-client     # lwip 当 client，连 Python echo
sudo ./run.sh "" tcp-server     # lwip 当 server，Python 当 client
sudo ./run.sh "" mqtt-client    # lwip 连 Python MQTT broker
sudo ./run.sh "" mqtt-broker    # Python MQTT client 连固件 broker
sudo ./run.sh "" http-client
sudo ./run.sh "" tls-client
sudo ./run.sh "" https-client
sudo ./run.sh "" mqtts-client
```

- **链路自动选择**：有线网卡 UP（`en*`/`eth*` 且 `carrier=1`）→ AF_PACKET 绑真实网卡；否则自动建 TAP（`192.168.99.1/24`，lwip 用 `.2`）。
- **依赖**：root（AF_PACKET / `/dev/net/tun`）、Python 3；TLS 相关还需要 host 版 mbedTLS（配置须加 `-DCMAKE_POLICY_VERSION_MINIMUM=3.5`）。
- **覆盖**：tcp_client / tcp_server / mqtt_client / mqtt_broker / http_client / tls_client / https_client / mqtts_client。
- **未覆盖**：`pppif`（4G 模组）；`usbethif` 的真实硬件枚举仍需硬件，Renode 侧已由虚拟 USB HAL 覆盖。

## 目录

```
test/
├── CMakeLists.txt          固件工程（include 库导出的 usage）
├── run.sh                  构建 + 运行入口
├── board/                  板级：src（board.c + HAL 实现，含 hal_usb_virtual.c）/ inc / config（四后端 .config）/ dts / linker / renode
├── common/                 check / check_eq、TestCase 基类、hw-spin
├── cases/
│   ├── hal/                hal_cases.{hh,cc}  —— 00/01/02/03/05/06/07
│   ├── vfs/                vfs_cases.{hh,cc} + vfs_disproof.cc —— 04/08/09/10/11/20
│   └── runtime/            runtime_cases.{hh,cc} —— 12/13/14/17/18
├── app/                    用例注册表（runner）+ 测试任务（裸机直接跑，RTOS 建任务）
├── host/                   本机强压项目（lifecycle / logic / network，run.sh 子命令）
├── net-host/               真实 lwIP + TAP 网络项目（需 root）
└── main/main.cc            入口：mini_tree_init → 起测试 → 汇总
```

用例按组集中到少量文件；编号、tag、标题与断言保持不变。host 与本机测试不进入固件构建。
```

编号 00–14 连续（另有 17/18/20）：11 是破坏性用例（真 IWDG 复位，只能显式点名），12 起是 runtime 组，
12 用的是**后端原生**任务 API（`xscheduler_task_create` / `xTaskCreate` /
`rt_thread_create` / `mini_os_thread_create`），不走内部可移植层。

## 每个用例测了什么

按 `./run.sh --list` 的编号。括号里是这条用例的关键断言（全部来自 `check()` / `check_eq()`）。

| 编号 | tag | 测的内容 |
|---|---|---|
| 00 | `smoke` | **寄存器级冒烟**：不经 HAL，直接读改写 GPIO（BSRR 置位/复位反映到 ODR、IDR 跟随、Port A/B 互不干扰、MODER 回读）、ADC（ADEN 能锁存、ADSTART 能真的走完一次转换、DR 落在 16 位范围）、FDCAN（core release 寄存器可读写）。目的只是证明"模型是活的"，后面用例失败时能排除"外设根本没反应"。 |
| 01 | `gpio` | **GPIO HAL 全函数**：init/deinit（含 `is_used` 标记、MODER、端口时钟使能）、set/get level、toggle、mode、pull（PUPDR）、speed（OSPEEDR）、output type（开漏/推挽）、AF（AFR0/AFR1 两套寄存器都覆盖：PA5 用 AFR0、PB14 用 AFR1，并验证两个引脚互不串）、空指针与重复 deinit 的拒绝。 |
| 02 | `uart` | **UART HAL**：init/引脚复用（PA9/PA10 AF7）/BRR=115200、UE/TE/RE 位、写发送、空缓冲与零长度边界、空闲接收超时、DMA 未实现返回 `NOTSUPP`、以及**双节点互收**（USART2→USART3 来回各一次，靠 Renode 的 UART hub）。 |
| 03 | `spi` | **SPI HAL**：总线 init（基址缓存、bus_ready）、hw_open（SPE、CFG1 位宽、CFG2 master、CS 空闲高、MOSI 复用）、与 Renode 从机的**主从交换**（A5 5A 3C 99 逐字节比对）、4 字节同步传输的 CR2 TSIZE、从机队列取空后读回 0x00、只发/只收、动态改 16 位 + LSB 再改回 8 位 MSB、异步与从机 API 均 `NOTSUPP`、关闭后 SPE 清零/CS 抬高。 |
| 04 | `dts` | **设备树与直接注入**：编译期 DTS 表（22 个节点）里按 label / compatible 查找、节点全路径与 status、逐条属性值（uart-base/baud/tx-pin/af、gpio-port/pin/mode/clk、spi-base 与三根引脚）、缺失 label/prop 返回哨兵、SPI host 级联 1 个 client、probe 顺序表长度；然后**用 DTS 里的数值真的驱动一次 UART 与 GPIO**（init→open→写→BRR 校验 / 置高置低）。 |
| 05 | `adc` | **ADC HAL**：device_init 绑定、hal_adc_init（ADEN、CFGR 分辨率、SQR1 序列长度与首通道）、start/stop、poll_for_conversion 与状态、单通道 read_value、通道表（数量、id、采样时间）与越界/负索引拒绝、删通道后序列同步收缩、deinit_all 清 ADEN 并解绑、四条 DMA 接口全部 `NOTSUPP`、空指针守卫。 |
| 06 | `can` | **FDCAN HAL**：总线 host 绑定与重入、hw_open（退出 INIT、开回环 TEST.LBCK、位时序写入）、过滤器（ANFS/ANFE 路由到 FIFO0）、状态读取、**回环收发**（标准帧 + 扩展帧，ID/DLC/负载/EFF 标志）、空 FIFO 的超时与零超时 `AGAIN`、非法 DLC/FIFO 索引拒绝、FIFO1 `NOTSUPP`；再切普通模式经 Renode CAN hub 做**双节点互通**（两个方向各一帧，并验证发送方不回收自己的帧）。 |
| 07 | `i2c` | **I2C HAL**：host/dev 绑定、hw_open（CR1 PE）、写 4 字节、读 4 字节、与回显从机（0x50）的内容比对、先写后读的合并事务、无应答从机的干净失败、空/零长度边界、三条 DMA 接口 `NOTSUPP`、关闭后 PE 清零。 |
| 08 | `vfs-core` | **VFS 核心链路**：设备树初始化 + 设备数（22）+ probe 幂等；按 label / compatible 找设备；`device_open`→`set/get/toggle`→`close` 走的是 `file_operations` 而不是 HAL 直调；同一套流程**分两遍跑**——裸机在 xtask 协程里（`PT_DELAY` 主动让出，验证不会阻塞主循环），RTOS 在测试任务里；还验证 `device priv` 绑定与协程/任务序列完整。 |
| 09 | `vfs-periph` | **每类外设都走一遍 VFS**（open → ioctl → 校验 → close）：ADC（通道数、poll、读值）、DAC（写读一致 + 启动输出）、TIM（PWM 更新、读 ARR=249、裸标量参数尺寸不匹配被拒、读计数器）、SPI（close+open 复位格式后做 4 字节全双工）、I2C（写 4 读 4 回显一致）、CAN（回环收帧，ID=0x321 / DLC=4）、**USB**（双 CDC 虚拟串口各 `reg` 独立收发/部分读/无串扰，HID 双向 Report 与 report-id，虚拟网卡 MAC=02:..:22 / MTU=1514 / 二层帧回环且对端 MAC 不冲突）。 |
| 10 | `wdt-rtc` | **看门狗与 RTC（经 VFS）**：RTC 设置/读取时间（年月日时分全部比对）、亚秒计数器在走、重复读取仍有效且日期小时不被走时打乱、闹钟 A 与唤醒定时器的设置/取消、强制停止；IWDG 打开并启动、喂狗、改超时到 3s、改完再喂、零尺寸参数被拒、拉到上限再恢复到 2s（反算 PR=2 / RLR=3999 回读）、周期喂狗下不死、收尾留最长超时。 |
| 11 | `iwdg-reset` | **真复位**（破坏性，默认不跑，`./run.sh 11` 才跑）：开 IWDG 100ms 超时后**故意不喂**，断言机器被复位；靠 backup SRAM 里的标记跨复位存活来区分"重启过"与"没跑起来"。所以它和其它用例不能连跑。 |
| 12 | `backend-task` | **后端原生任务 API 的可调度性**（故意不走内部可移植层）：bare 用 `xscheduler_task_create` 建周期任务，先断言"不推 tick 就不跑"，再推 8 个 tick 断言正好跑 8 次、调度时钟前进；FreeRTOS `xTaskCreate`（任务末尾 `vTaskDelete(NULL)`）；RT-Thread `rt_thread_create`+`rt_thread_startup`；mini-os `mini_os_thread_create`。三者都用 5ms 轮询等任务把计数/标志写完（单次长延时会被高优先级主任务抢在中间读到半成品）。 |
| 13 | `coroutine` | **多协程交错**（裸机 xtask protothread 专用，其它后端只有一条 skip 断言）：两个协程各自 `PT_DELAY`，断言事件序列 6 条、A 先 B 后、延时短的先醒（`b` 早于 `a`）、各自只被调度 3 次（`PT_END` 之后不再进入）、总 tick ≤ 20（证明是并行推进而不是串行相加）；结束时把 TCB 摘链。 |
| 14 | `event-bus` | **事件总线**（用 `event_bus_start_poll` 手动推进，不建分发任务，四后端一致）：区间订阅两个范围、投递命中区间且单轮只消费 1 条、参数与 ID 原样传递、另一区间不被打扰、无人订阅的 ID 被消费但不算丢弃、队列打满后继续投递返回 `NOSPC` 且丢弃计数增长、一次 poll 排空整队、封表后订阅被拒。 |

**17 `bottom-half` / 18 `net-api` / 20 `disproof` / 21 `bug-regress`**（运行时与回归组补充）：
17 走 `bh/work_queue` 的无界 FIFO + `CLZ` 优先级 + 执行期补跑/抢占（`mini_os` 后端下内联转发到内核 `src/workqueue.c`）；18 在 `CONFIG_LWIP` 配置下跑 TCP 回环 echo，并在 net/net-* 配置追加 `ethif` 与 `usbethif` 的 ARP 解析、链式 pbuf 发送回归；20 校验各类非法输入/状态被干净拒绝；21 是 `mini_slot` 越界写 / 裸机多队列位图等历史 Bug 回归。

**没有覆盖的部分**（都是已知留白，不是漏跑）：UART/SPI/I2C 的中断与 DMA 路径（实现返回
`NOTSUPP`，用例只断言"干净地拒绝"）、CAN 的 RX FIFO1、RTC 闹钟中断派发、`pppif`（4G 模组）、
真实 USB 控制器硬件枚举（Renode 用 `hal_usb_virtual.c` 虚拟 HAL 覆盖 VFS/lwIP 全链路）。

## 排错

- **屏幕上看不到逐条输出**：Renode 1.17 的文件串口后端会把同一段约 4KB 内容重复写，
  所以脚本只显示进度 + 失败项 + 汇总，逐条在日志里。
- **`RESULT` 后面的内容**：不喂狗时机器会自己重启再跑一遍，脚本拿到第一个 `RESULT`
  就杀掉 Renode，汇总也只看第一遍。
- **改动不生效**：`TEST_FILTER` 是编译期宏，用 `--no-build` 时改筛选器无效。
- **链接报 `undefined reference`**：先确认 `-DMT_BUILD` 指对了后端目录（`mt-bare`
  ≠ `mt-freertos`），内核归档在子目录里，测试工程的链接用的是 `GLOB_RECURSE`。
