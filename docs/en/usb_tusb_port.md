# USB Device Subsystem & Board Porting

> The USB device path is now **`vfs/usb` + `hal/usb`** (the old `bus/usb` layer has been removed). A built-in TinyUSB Device backend is enabled by default, so a board only implements 4 hardware hooks; disabling the built-in backend lets a vendor USB SDK or CherryUSB override `hal_usb_*` instead. Related: [peripherals.md](peripherals.md) · [device_tree_porting.md](device_tree_porting.md) · [net.md](net.md)

| Item | Content |
| :--- | :--- |
| **Audience** | USB Device / board bring-up |
| **Related** | [peripherals.md](peripherals.md) · [device_tree_porting.md](device_tree_porting.md) · [net.md](net.md) · [ecosystem.md](ecosystem.md) |

---

## 1. Layers & Files

| Layer | Path | Responsibility |
| :--- | :--- | :--- |
| HAL contract | `hal/usb/hal_usb.{h,c}` | 4 mandatory hardware hooks + weak stack lifecycle / event callback / non-blocking CDC·NET·HID data plane |
| Built-in TinyUSB backend | `hal/usb/hal_usb_tusb.c`, `hal_usb_tusb_desc.c` | Default composite device (CDC-ACM ×N / HID / ECM-RNDIS-NCM); event-driven `usb_daemon` thread (RTOS) or `hal_usb_poll()` (bare metal) |
| OSAL glue | `board/include/tusb_os_custom.h`, `board/include/tusb_config.h` | Critical sections, semaphores and config that run TinyUSB on mini-os / FreeRTOS / RT-Thread / bare metal |
| VFS controller / classes | `vfs/usb/vfs-usb.{h,c}` | Controller `mt-usb` and class interfaces `mt-usb-cdc-acm` / `mt-usb-cdc-ecm` / `mt-usb-hid`; `file_operations` + `USB_CMD_*` ioctls |
| NIC adapter | `net/port/usb/usbethif.{h,c}` | Bridges the `usb0_net0` virtual NIC to an lwIP `netif` (`usb_ethif_init_device` + `usb_ethif_poll`) |
| DTS templates | `board/dtsi/vfs/vfs-usb.dtsi`, `board/define/vfs/board_define_usb.h` | Node examples / DTS property macros |

---

## 2. Board Bring-up Steps

1. **Implement the 4 hardware hooks** in `hal/usb/hal_usb.c` (strong symbols over weak defaults):
   - `hal_usb_hw_init(dev, cfg)`: enable clocks / release reset / configure PHY or DP·DM pins and fill `dev->cfg`;
   - `hal_usb_hw_deinit(dev)`: reverse initialization;
   - `hal_usb_irq_enable(dev)` / `hal_usb_irq_disable(dev)`: enable / disable the NVIC IRQ;
   - call `hal_usb_irq_handler(rhport)` from the chip's USB ISR.
2. **Configure Kconfig** (`.config`):
   - `CONFIG_USB=y`: enable the USB Device subsystem;
   - `CONFIG_USB_TINYUSB=y` (default): use the built-in TinyUSB backend; you **must** also set `CONFIG_USB_TUSB_MCU` (an `OPT_MCU_*` value, e.g. STM32H7=`306`, STM32F4=`304`, CH32V307=`2200`) and `CONFIG_USB_TUSB_DCD_SRC` (DCD source relative to `tinyusb/src`, e.g. `portable/synopsys/dwc2/dcd_dwc2.c`), otherwise `tusb_config.h` fails with `#error`;
   - choose class switches as needed: `CONFIG_USB_CDC` / `USB_CDC_COUNT` / buffer sizes, `CONFIG_USB_HID` / `USB_HID_COUNT`, `CONFIG_USB_NET` + `USB_NET_RNDIS` / `USB_NET_NCM` / `USB_NET_MTU` / `USB_NET_DEPTH`;
   - daemon thread: `CONFIG_USB_DAEMON_STACK_SIZE` (default 2048), `CONFIG_USB_DAEMON_PRIO` (default 26 on FreeRTOS, 2 on mini-os / RT-Thread).
3. **Register TinyUSB sources**: the board calls `mini_tree_register(LIB tinyusb <local-path>)`. TinyUSB core excludes DCD drivers; provide the DCD source via `CONFIG_USB_TUSB_DCD_SRC` (or compile it in the board target).
4. **Device tree**: copy the nodes from `board/dtsi/vfs/vfs-usb.dtsi` into the board `dts`, fill `usb-base` / `irqn` / `rhport` etc., and add class child nodes as needed.
5. To use the virtual NIC with lwIP: also enable `CONFIG_LWIP`, then call `usb_ethif_init_device()` from the board/application and pump `usb_ethif_poll()` from the poll loop or a task.

### Disabling the Built-in TinyUSB Backend

Set `# CONFIG_USB_TINYUSB is not set` (or `CONFIG_USB_TINYUSB=n`): neither `cmake/tinyusb.cmake` nor the TinyUSB core is compiled in. The board simply overrides `hal_usb_stack_init/deinit`, `hal_usb_register_event_cb`, `hal_usb_cdc_*`, `hal_usb_net_*`, `hal_usb_hid_*` and `hal_usb_poll` with its own stack; the VFS layer stays untouched.

---

## 3. Device Tree Bindings

Controller node:

| Property | Description |
| :--- | :--- |
| `compatible` | `"mt-usb"` |
| `reg` | Controller index |
| `usb-base` | USB controller register base (required) |
| `rhport` | Stack root port (defaults to `reg`) |
| `irqn` | USB IRQ number |
| `high-speed` | `0` = Full-Speed, `1` = High-Speed |
| `vbus-sense` | `0` = ignore VBUS, `1` = hardware VBUS sensing |
| `dma-enable` | `0` = FIFO/Slave, `1` = controller built-in DMA |
| `dp-port` / `dp-pin` / `dp-af`, `dm-*` | Optional DP/DM pins (not needed on chips with dedicated USB PHY pins) |

Child nodes (`reg` is the interface index within the class):

| `compatible` | Description | Extra properties |
| :--- | :--- | :--- |
| `"mt-usb-cdc-acm"` | CDC-ACM virtual UART, labels like `usb0_cdc0` / `usb0_cdc1` | — |
| `"mt-usb-cdc-ecm"` | CDC virtual NIC (ECM / RNDIS / NCM) | `mtu`, `mac-addr` |
| `"mt-usb-hid"` | Bidirectional HID (IN/OUT reports) | `report-id` |

---

## 4. VFS Interface & ioctls

- `device_open` / `device_read` / `device_write` / `device_close` are all non-blocking; `read` returns `0` (not an error) when no data is available. The VFS blocks on event callbacks + semaphores for `RX_READY` / `TX_READY` and wakes all waiters on `remove`.
- ioctls:

| Command | Argument | Applies to |
| :--- | :--- | :--- |
| `USB_CMD_GET_STATUS` | `struct vfs_usb_status *` (`mounted` / `connected` / `rhport` / `itf`) | all |
| `USB_CMD_GET_MAC` | `uint8_t[6]` | `mt-usb-cdc-ecm` |
| `USB_CMD_GET_MTU` | `uint16_t *` | `mt-usb-cdc-ecm` |
| `USB_CMD_SET_REPORT_ID` / `USB_CMD_GET_REPORT_ID` | `uint8_t` | `mt-usb-hid` |

---

## 5. Event & Pumping Model

- **RTOS (mini-os / FreeRTOS / RT-Thread / ESP-IDF)**: `tusb_os_custom.h` provides the single event queue; `hal_usb_tusb.c` creates a high-priority `usb_daemon` thread on first `stack_init`, blocked on a binary semaphore waiting for TinyUSB events and the network TX queue — zero polling while idle. The ISR only queues events and calls `hal_usb_irq_handler()`.
- **Bare metal**: `mini_tree_system_loop()` periodically calls the weak `hal_usb_poll()`, which advances TinyUSB tasks and network TX in a non-blocking way; event callbacks fire synchronously during that pump.
- Drivers register callbacks with `hal_usb_register_event_cb(rhport, cls, itf, cb, ctx)`; event bits are `HAL_USB_EVT_RX_READY` / `TX_READY` / `CONN_CHG`.

---

## 6. Verification

1. `dtc-lite` generates the USB node table (device-count / probe-order assertions).
2. Run `test/run.sh --os bare vfs-periph` and `--os net net-api` against the test board's virtual HAL (`test/board/src/hal_usb_virtual.c`, no real USB controller needed): dual CDC independent RX/TX, bidirectional HID reports, virtual NIC MAC/MTU/L2 frames, `usbethif` ARP resolution and chained-pbuf TX.
3. On real hardware after enumeration, check `mounted` / `connected` from `USB_CMD_GET_STATUS`, CDC loopback, HID reports and (if enabled) lwIP ping.
