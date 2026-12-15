# 积木型开源生态

> mini_tree 中间件本体提供设备模型、VFS/Bus/HAL、统一接口与运行时服务；**不把所有能力塞进核心**。
>
> 能力扩展走 **积木型链接**：需要什么能力，就按需链入对应开源库，用板级 port 补齐配置与硬件胶水。
>
> **`lib/` 只保留 mini-os 与 mini-ota 两个 git 子模块**。FreeRTOS、RT-Thread（含 Nano）以及所有第三方库都由板级 `mini_tree_register(LIB <name> <本地路径>)` 显式注册；mini-tree 不内置、不联网拉取。**不接入**需付费商业授权的闭源中间件。许可证见各库及 [`NOTICE`](../NOTICE)。

| 项 | 内容 |
| :--- | :--- |
| **读者** | 平台集成、应用开发、想扩展生态的人 |
| **相关** | [architecture.md](architecture.md) · [getting_started.md](getting_started.md) · [../README.md](../README.md) · [../NOTICE](../NOTICE) |

---

## 0. 全部外部库显式注册

| 策略 | 做法 | 组件 |
| :--- | :--- | :--- |
| **子模块（保留）** | `lib/` 下仅有 mini-os / mini-ota | **mini-os**、**mini-ota** |
| **本地注册** | `mini_tree_register(LIB <name> <本地路径>)`，自动 `add_subdirectory` 并链接其 target | FreeRTOS、RT-Thread / Nano、LVGL、cJSON、littlefs、FatFs、coreMQTT… |
| **内部适配** | mini-tree 的 net/USB/OTA 真正用到的少量库 | lwIP、coreMQTT、coreHTTP、Mbed TLS、TinyUSB |

实现：`cmake/dep_fetch.cmake` 的 `mini_tree_dep_get()` 只查 `LIB` 注册路径，缺失直接报错，**不联网**。

---

## 1. 为什么是「积木」

| 原则 | 含义 |
| :--- | :--- |
| **开源积木** | 均为开源项目；商用前请复核各库 `LICENSE` |
| **全部外部库显式注册** | 板级必须给出本地路径；没有注册就不会被编入，也不会联网 |
| **核心保持瘦** | 中间件不绑定厂商 SDK，也不强制带齐 GUI / 文件系统 |
| **按需链接** | 只有注册的库才 `add_subdirectory` 并链接 |
| **一个入口** | 统一用 `mini_tree_register(LIB ...)`，不再为每个库维护 `cmake/<name>.cmake` |
| **板级补 port** | 配置头（如 `lv_conf.h`、`lwipopts.h`）与 diskio/SPI/显示 flush 等由平台提供 |

```
┌──────────────────────────────────────────────────────────┐
│  应用 / 产品策略（选积木：网络？GUI？OTA？存储？）          │
└────────────────────────────┬─────────────────────────────┘
                             │ mini_tree_register(LIB ...)
┌────────────────────────────▼─────────────────────────────┐
│  OS 内核 + 外部库（全部本地路径）                          │
└────────────────────────────┬─────────────────────────────┘
                             │ 设备 / ioctl / EventBus
┌────────────────────────────▼─────────────────────────────┐
│  mini_tree 核心：board · vfs · bus · hal · system │
└────────────────────────────┬─────────────────────────────┘
                             │ 板级 DTS + 强符号 HAL
┌────────────────────────────▼─────────────────────────────┐
│  芯片 SDK / 引脚 / Flash 分区 / 显示与网卡硬件             │
└──────────────────────────────────────────────────────────┘
```
（分层示意：应用选积木 → 基础设施 lib/Fetch → 核心 → 板级硬件。）

接入更多**开源**库只需在产品 CMake 里 `mini_tree_register(LIB <name> <本地路径>)`：库自己的顶层 `CMakeLists.txt` 负责构建，mini-tree 负责 `add_subdirectory` 并链接它定义的 target。

---

## 2. 已接入的开源库

按能力分类。版本由板级注册的本地源码决定，mini-tree 不固定版本、不下载。

### 2.1 内核 / 调度（基础设施）

| 库 | 路径 | 版本 | 作用 | 接入方式 |
| :--- | :--- | :--- | :--- | :--- |
| mini-os | `lib/mini-os` 子模块 | 随子模块 | 最小 RTOS 内核（仅 Cortex-M） | `LIB mini-os <path>` |
| FreeRTOS | 本地路径 | 由板级提供 | RTOS 内核，使用其顶层 CMake | `LIB freertos <path>` |
| RT-Thread / Nano | 本地路径 | 由板级提供 | RTOS 内核，自动识别标准版 / Nano | `LIB rt-thread <path>` / `LIB rt-nano <path>` |
| （裸机） | `time_slice/task` | — | 协作式调度（默认） | 不注册任何 RTOS |

### 2.2 连接与协议

| 库 | 路径 | 版本 | 作用 | 接入方式 |
| :--- | :--- | :--- | :--- | :--- |
| TinyUSB | 本地路径 | 板级提供 | USB Device 协议栈（默认内置后端） | `LIB tinyusb <path>` + `CONFIG_USB_TUSB_MCU` / `CONFIG_USB_TUSB_DCD_SRC`（板级仅实现 `hal_usb` 4 个硬件钩子） |
| lwIP | 本地路径 | 板级提供 | TCP/IP | `LIB lwip <path>` + `lwipopts.h` |
| coreMQTT | 本地路径 | 板级提供 | MQTT 客户端 | `LIB coremqtt <path>` + `core_mqtt_config.h` |

### 2.3 人机与输入

| 库 | 路径 | 版本 | 作用 | 接入方式 |
| :--- | :--- | :--- | :--- | :--- |
| LVGL | 本地路径 | 板级提供 | 彩色 GUI | `LIB lvgl <path>` + `lv_conf.h` |
| u8g2 | 本地路径 | 板级提供 | 单色/OLED | `LIB u8g2 <path>` |
| MultiButton | 本地路径 | 板级提供 | 多按键状态机 | `LIB multibutton <path>` |

### 2.4 日志

| 库 | 路径 | 版本 | 作用 | 接入方式 |
| :--- | :--- | :--- | :--- | :--- |
| EasyLogger | 本地路径 | 板级提供 | 日志 | `LIB easylogger <path>` |

### 2.5 OTA / 引导

| 库 | 路径 | 版本 | 作用 | 接入方式 |
| :--- | :--- | :--- | :--- | :--- |
| mini-ota | `lib/mini-ota` 子模块 | 随子模块 | 引导 + OTA（`bootutil` 下载/校验/激活/回滚 + `algorithm` CRC/SHA/AES） | `LIB mini-ota <path>` 或子模块路径 + `CONFIG_MINI_OTA` |

---

## 3. 典型积木组合（示例）

| 产品形态 | 建议积木 |
| :--- | :--- |
| 裸机仪表 / 小屏 | OS_BARE + u8g2 或 LVGL（经 `ui/` 胶水层 + `DISPLAY_CMD_*`）+ MultiButton + EasyLogger |
| 联网传感器 | FreeRTOS/RTT + lwIP + coreMQTT |
| USB 大容量 / 网卡 | TinyUSB +（可选）FatFs / lwIP |

---

## 4. 怎么再接一块新积木

1. 在顶层调用 `mini_tree_register(LIB <name> <本地路径>)`；路径下要有顶层 `CMakeLists.txt`。
2. 该库自己定义 target：`<name>` 或 `<name>::<name>`；mini-tree 自动 `add_subdirectory` 并链接。
3. 只有 mini-tree 内部真正要用的库，才额外放 `cmake/<name>.cmake` 适配。
4. 更新 `README` / 本文档 / [`NOTICE`](../NOTICE)；产品工程提供 port。

策略：**只接开源；全部本地注册，不联网拉取、不在仓内 vendor 第三方源码。**

---

## 5. 和中间件核心的边界

- **可以**：在应用或板级服务里调用开源库 API；经 `device_*` / EventBus 与中间件协作。
- **不要**：在 `vfs/` / `bus/` 公共头强绑某个 GUI 实现，或把厂商 HAL typedef 泄漏进中间件公共 API。
- **南向**：Flash/显示/网卡仍通过板级 HAL 或 port 回调接触硬件，保持「硬件直投、中间件不绑 SDK」。
- **UI 胶水层（不在 mini_tree 里）**：LVGL / u8g2 的 flush 回调经 `<project>/ui/display/display_ui_bridge.h` 统一入口，走 `device_ioctl(DISPLAY_CMD_*)` 触显示硬件；不直调 `bus_*` / `hal_*`，换屏仅需更换 device 指针。LVGL / u8g2 由板级 `LIB` 注册，中间件不感知 UI 层。

产品驱动（39 个）位于 `drivers/<chip>/{include,src}`，是生态的一部分但走本仓 `DRIVER_REGISTER` 契约，与积木库互不绑定。

---

## 6. 致谢

mini_tree 的积木生态建立在广大开源作者与社区之上。感谢（排名不分先后）：

| 项目 | 上游 | 致谢要点 |
| :--- | :--- | :--- |
| FreeRTOS | Amazon FreeRTOS / FreeRTOS.org | 实时内核 |
| RT-Thread | RT-Thread 团队 | 国产 RTOS 与组件生态 |
| TinyUSB | Ha Thach 与贡献者 | 可移植 USB 栈 |
| lwIP | Savannah / lwIP 社区 | 轻量 TCP/IP |
| coreMQTT | FreeRTOS / Amazon | 嵌入式 MQTT |
| SFUD / EasyFlash / FlashDB / EasyLogger | armink 与贡献者 | Flash 驱动与日志工具链 |
| littlefs | littlefs-project | 掉电安全文件系统 |
| FatFs | ChaN | 通用 FAT 文件系统 |
| MCUBoot | MCUBoot / Zephyr 等贡献者 | 安全启动与升级 |
| LVGL | kisvegabor 与 LVGL 社区 | 嵌入式 GUI |
| u8g2 | olikraus 与贡献者 | 单色显示库 |
| MultiButton | 0x1abin 与贡献者 | 按键状态机 |

若遗漏署名或许可表述有误，欢迎提 Issue / PR 更正。完整版权与许可声明以各组件目录内文件及 [`NOTICE`](../NOTICE) 为准。
