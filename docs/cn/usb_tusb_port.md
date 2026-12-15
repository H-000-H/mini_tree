# USB Device 子系统与板级移植

> USB 设备通路已经改为 **`vfs/usb` + `hal/usb` 两层**（原 `bus/usb` 已移除）。默认内置 TinyUSB Device 后端，板级只需实现 4 个硬件钩子；也可关闭内置后端改为原厂 USB 库 / CherryUSB 强覆盖。相关：[peripherals.md](peripherals.md) · [device_tree_porting.md](device_tree_porting.md) · [net.md](net.md)

| 项 | 内容 |
| :--- | :--- |
| **读者** | 接 USB Device / 板级端口 |
| **相关** | [peripherals.md](peripherals.md) · [device_tree_porting.md](device_tree_porting.md) · [net.md](net.md) · [ecosystem.md](ecosystem.md) |

---

## 1. 分层与文件

| 层 | 路径 | 职责 |
| :--- | :--- | :--- |
| HAL 契约 | `hal/usb/hal_usb.{h,c}` | 硬件钩子（4 个必选）+ 协议栈生命周期 / 事件回调 / CDC·NET·HID 非阻塞数据面（weak 可覆盖） |
| 内置 TinyUSB 后端 | `hal/usb/hal_usb_tusb.c`、`hal_usb_tusb_desc.c` | 默认复合设备（CDC-ACM ×N / HID / ECM-RNDIS-NCM），事件驱动 `usb_daemon` 线程（RTOS）或 `hal_usb_poll()`（裸机） |
| OSAL 适配 | `board/include/tusb_os_custom.h`、`board/include/tusb_config.h` | 让 TinyUSB 跑在 mini-os / FreeRTOS / RT-Thread / 裸机上的临界区、信号量与配置 |
| VFS 控制器 / 类 | `vfs/usb/vfs-usb.{h,c}` | 设备树控制器 `mt-usb` 与功能类接口 `mt-usb-cdc-acm` / `mt-usb-cdc-ecm` / `mt-usb-hid`，`file_operations` + `USB_CMD_*` ioctl |
| 网卡适配 | `net/port/usb/usbethif.{h,c}` | 把 `usb0_net0` 虚拟网卡接成 lwIP `netif`（`usb_ethif_init_device` + `usb_ethif_poll`） |
| 设备树模板 | `board/dtsi/vfs/vfs-usb.dtsi`、`board/define/vfs/board_define_usb.h` | 节点示例 / DTS 属性宏 |

---

## 2. 板级必做步骤

1. **实现 4 个硬件钩子**（`hal/usb/hal_usb.c`，强符号覆盖 weak）：
   - `hal_usb_hw_init(dev, cfg)`：开时钟 / 释放复位 / 配置 PHY 或 DP·DM 引脚，填 `dev->cfg`；
   - `hal_usb_hw_deinit(dev)`：反初始化；
   - `hal_usb_irq_enable(dev)` / `hal_usb_irq_disable(dev)`：使能 / 关闭 NVIC 中断；
   - 在芯片 USB 中断服务函数里调用 `hal_usb_irq_handler(rhport)`。
2. **配置 Kconfig**（`.config`）：
   - `CONFIG_USB=y`：启用 USB Device 子系统；
   - `CONFIG_USB_TINYUSB=y`（默认）：使用内置 TinyUSB 后端；**必须**同时设置 `CONFIG_USB_TUSB_MCU`（`OPT_MCU_*` 数值，如 STM32H7=`306`、STM32F4=`304`、CH32V307=`2200`）与 `CONFIG_USB_TUSB_DCD_SRC`（相对 `tinyusb/src` 的 DCD 源，如 `portable/synopsys/dwc2/dcd_dwc2.c`），否则 `tusb_config.h` 会 `#error`；
   - 按需选择类开关：`CONFIG_USB_CDC` / `USB_CDC_COUNT` / 缓冲大小，`CONFIG_USB_HID` / `USB_HID_COUNT`，`CONFIG_USB_NET` + `USB_NET_RNDIS` / `USB_NET_NCM` / `USB_NET_MTU` / `USB_NET_DEPTH`；
   - 守护线程：`CONFIG_USB_DAEMON_STACK_SIZE`（默认 2048）、`CONFIG_USB_DAEMON_PRIO`（FreeRTOS 默认 26，mini-os / RT-Thread 默认 2）。
3. **注册 TinyUSB 源码**：板级用 `mini_tree_register(LIB tinyusb <本地路径>)`；TinyUSB 核心不包含 DCD，DCD 源由 `CONFIG_USB_TUSB_DCD_SRC` 指定（或板级目标自行编译）。
4. **设备树**：复制 `board/dtsi/vfs/vfs-usb.dtsi` 节点到板级 `dts`，填 `usb-base` / `irqn` / `rhport` 等，按需挂功能类子节点。
5. 若使用虚拟网卡接 lwIP：同时开启 `CONFIG_LWIP`，板级/应用调用 `usb_ethif_init_device()` 并在轮询或任务中调用 `usb_ethif_poll()`。

### 关闭内置 TinyUSB（自定义协议栈）

设置 `# CONFIG_USB_TINYUSB is not set`（或 `CONFIG_USB_TINYUSB=n`）：`cmake/tinyusb.cmake` 与 TinyUSB 核心均不编入，板级自行强覆盖 `hal_usb_stack_init/deinit`、`hal_usb_register_event_cb`、`hal_usb_cdc_*`、`hal_usb_net_*`、`hal_usb_hid_*` 与 `hal_usb_poll` 等数据面接口即可，VFS 层无需改动。

---

## 3. 设备树绑定

控制器节点：

| 属性 | 说明 |
| :--- | :--- |
| `compatible` | `"mt-usb"` |
| `reg` | 控制器序号 |
| `usb-base` | USB 控制器寄存器基址（必填） |
| `rhport` | 协议栈根口号（默认取 `reg`） |
| `irqn` | USB 中断号 |
| `high-speed` | `0` = Full-Speed，`1` = High-Speed |
| `vbus-sense` | `0` = 不检测 VBUS，`1` = 硬件 VBUS 检测 |
| `dma-enable` | `0` = FIFO/Slave，`1` = 控制器内建 DMA |
| `dp-port` / `dp-pin` / `dp-af`、`dm-*` | 可选 DP/DM 引脚（专用 PHY 引脚芯片无需填） |

子节点（`reg` 为同类接口索引）：

| `compatible` | 说明 | 专有属性 |
| :--- | :--- | :--- |
| `"mt-usb-cdc-acm"` | CDC-ACM 虚拟串口，label 例 `usb0_cdc0` / `usb0_cdc1` | — |
| `"mt-usb-cdc-ecm"` | CDC 虚拟网卡（ECM / RNDIS / NCM） | `mtu`、`mac-addr` |
| `"mt-usb-hid"` | 双向 HID（IN/OUT Report） | `report-id` |

---

## 4. VFS 接口与 ioctl

- `device_open` / `device_read` / `device_write` / `device_close` 均非阻塞；无数据时 `read` 返回 `0`（不返错）。VFS 内部用事件回调 + 信号量阻塞等待 `RX_READY` / `TX_READY`，并在 `remove` 时唤醒所有等待者。
- ioctl：

| 命令 | 参数 | 适用 |
| :--- | :--- | :--- |
| `USB_CMD_GET_STATUS` | `struct vfs_usb_status *`（`mounted` / `connected` / `rhport` / `itf`） | 全部 |
| `USB_CMD_GET_MAC` | `uint8_t[6]` | `mt-usb-cdc-ecm` |
| `USB_CMD_GET_MTU` | `uint16_t *` | `mt-usb-cdc-ecm` |
| `USB_CMD_SET_REPORT_ID` / `USB_CMD_GET_REPORT_ID` | `uint8_t` | `mt-usb-hid` |

---

## 5. 事件与推进模型

- **RTOS（mini-os / FreeRTOS / RT-Thread / ESP-IDF）**：`tusb_os_custom.h` 建立唯一事件队列；`hal_usb_tusb.c` 在首次 `stack_init` 时创建高优先级 `usb_daemon` 线程，阻塞在二值信号量上等待 TinyUSB 事件与网络 TX 队列，平时零轮询；ISR 只做入队与 `hal_usb_irq_handler()`。
- **裸机**：`mini_tree_system_loop()` 周期调用弱函数 `hal_usb_poll()`，非阻塞推进 TinyUSB 任务与网络发送；事件回调在推进过程中同步触发。
- 板级/驱动注册回调：`hal_usb_register_event_cb(rhport, cls, itf, cb, ctx)`，事件位 `HAL_USB_EVT_RX_READY` / `TX_READY` / `CONN_CHG`。

---

## 6. 验证

1. `dtc-lite` 能生成 USB 节点表（设备计数 / probe 顺序断言）。
2. 用测试板的虚拟 HAL（`test/board/src/hal_usb_virtual.c`，不依赖真实 USB 控制器）跑 `test/run.sh --os bare vfs-periph` 与 `--os net net-api`：覆盖双 CDC 独立收发、HID 双向 Report、虚拟网卡 MAC/MTU/二层帧、`usbethif` ARP 解析与链式 pbuf 发送。
3. 真实硬件上枚举后检查 `USB_CMD_GET_STATUS` 的 `mounted` / `connected`、CDC 收发、HID Report 与（如启用）lwIP ping。
