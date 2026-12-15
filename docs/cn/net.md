# net/ — 网络协议栈胶水

> 基于 lwIP + coreMQTT 的薄包装网络层，只经 device/VFS 模型触硬件。

| 项 | 内容 |
| :--- | :--- |
| **读者** | 需要接入 MQTT / TCP 通信或网卡适配的工程师 |
| **前置** | 已读 [architecture.md](architecture.md) · [ecosystem.md](ecosystem.md) |
| **相关** | [file_index.md](file_index.md) · [usb_tusb_port.md](usb_tusb_port.md) |

---

## 目录

1. [分层架构](#1-分层架构)
2. [文件清单](#2-文件清单)
3. [错误码体系](#3-错误码体系)
4. [模块说明](#4-模块说明)
5. [Kconfig 集成](#5-kconfig-集成)
6. [设计决策](#6-设计决策)

---

## 1. 分层架构

```
┌──────────────────────────────────────────┐
│ 应用层                                    │
│   mqtt_client_init / _connect / _publish │
└──────────────────┬───────────────────────┘
                   │
┌──────────────────▼───────────────────────┐
│ mqtt_client（coreMQTT v5 薄包装）          │
│   报文编解码 / 状态机 / 心跳 → coreMQTT    │
└──────────────────┬───────────────────────┘
                   │ TransportInterface_t
┌──────────────────▼───────────────────────┐
│ transport_glue                            │
│   network_transport_write / read          │
│   桥接 core 库 int32_t 签名 ↔ tcp_client │
└──────────────────┬───────────────────────┘
                   │ FIFO（环形缓冲）
┌──────────────────▼───────────────────────┐
│ tcp_client / tcp_server（lwIP TCP 包装）   │
│   异步发送 + 连接状态机 + RX FIFO          │
└──────────────────┬───────────────────────┘
                   │ lwIP pcb
┌──────────────────▼───────────────────────┐
│ 网卡层                                    │
│   ethif (ETH) / pppif / usbethif (USB)    │
└──────────────────────────────────────────┘
```

调用规则：上层协议（mqtt_client）→ 传输适配（transport_glue）→ 底层传输（tcp_client）→ lwIP → 网卡。加密通道（mqtts / https）不走 transport_glue，由各自包装层直接基于 lwIP `altcp_tls` 封装。

---

## 2. 文件清单

> 已全量纳入主仓库管理（含基础链路与 TLS/HTTP/HTTPS/MQTTS/Broker 扩展）：

- 网卡适配：`port/ethif/ethif.{c,h}`（片内 MAC/PHY，经 `vfs/eth`）、`port/pppif/pppif.{c,h}`、`port/usb/usbethif.{c,h}`。

| 路径 | 说明 |
| :--- | :--- |
| `port/mqtt/mqtt_client.{c,h}` | coreMQTT v5 薄包装，`NET_*` 错误码 |
| `port/mqtts/mqtts_client.{c,h}` | MQTTS（coreMQTT over `altcp_tls`） |
| `port/mqtt_broker/mqtt_broker.{c,h}` | 轻量 MQTT broker，供 host 侧联调 |
| `port/http/http_client.{c,h}` | HTTP 客户端（coreHTTP） |
| `port/https/https_client.{c,h}` | HTTPS 客户端（coreHTTP over `altcp_tls`） |
| `port/tls/tls_client.{c,h}` | TLS 通道（`altcp_tls` + mbedTLS） |
| `port/mqtt/core_mqtt_config.h` | coreMQTT 配置头 |
| `port/tcp/tcp_client.{c,h}` | TCP 客户端（`start/stop` 生命周期 + options + 状态回调 + FIFO） |
| `port/tcp/tcp_server.{c,h}` | TCP 服务端 |
| `port/transport_glue/transport_glue.{c,h}` | `network_transport_*` 适配层，桥接 tcp_client 与 coreMQTT `int32_t` 签名 |
| `port/net_error.h` | `NET_OK` / `NET_ERR_*` 错误码体系 |
| `port/pppif/pppif.{c,h}` | PPP 网卡 lwIP netif 适配 |
| `port/usb/usbethif.{c,h}` | TinyUSB CDC-NCM/RNDIS 网卡 lwIP netif 适配 |
| `README.md` | 线程模型、启动流程、加锁边界与验证状态（含 RTOS 后端死锁分析） |

---

## 3. 错误码体系

上层协议模块（transport_glue、mqtt_client）统一使用 `NET_*` 错误码，与底层 lwIP `err_t` 及内核错误码解耦。

| 符号 | 值 | 含义 |
| :--- | :--- | :--- |
| `NET_OK` | `0` | 成功 |
| `NET_ERR_INVAL` | `-EINVAL` | 入参非法（指针为 NULL、长度为 0、枚举越界） |
| `NET_ERR_CONN` | `-ENOTCONN` | 链路错误（未连接即收发 / 对端断开 / 建连失败） |
| `NET_ERR_TIMEOUT` | `-ETIMEDOUT` | 等待超时（TCP 建连 / 响应接收 / TX FIFO 腾挪） |
| `NET_ERR_NOSPC` | `-ENOSPC` | 缓冲不足（请求头组装 / 报文序列化放不下） |
| `NET_ERR_STATE` | `-EISCONN` | 状态冲突（已连接 / 建连中重复发起连接） |

底层错误在包装层边界翻译为 `NET_*`，业务侧无需感知 lwIP 内部错误。

> ⚠ `NET_ERR_*` 是 net 包装层**私有**命名空间（负 errno 语义），与 `status.h` 的 `MINI_ERR_*`（自持分段编号）**数值不同**，不可跨命名空间按数值比较；跨层请在本包装层边界翻译。

---

## 4. 模块说明

### 4.1 mqtt_client — coreMQTT v5 薄包装

- 报文编解码、状态机、心跳、重发、订阅确认全部由 coreMQTT 负责。
- 传输走 transport_glue（tcp_client FIFO 通道）。
- **不维护订阅表**：下行 PUBLISH 原样（主题指针 + 长度）交给唯一消息回调，业务侧自行按主题分流。
- 驱动模型：应用周期调用 `mqtt_client_process()`（内部即 `MQTT_ProcessLoop`）。
- 单缓冲设计：`CONFIG_MQTT_NET_BUFFER_SIZE`（默认 2048），收发共用。

### 4.2 tcp_client / tcp_server — lwIP TCP 包装

- **tcp_client**：生命周期为 `tcp_client_start(ctx, &options)` / `tcp_client_stop(ctx)`；配置集中在 `struct tcp_client_options`（`host` / `port` / 超时），状态经 `tcp_client_set_state_callback()` 上报。异步发送内部走 TX FIFO + `poll_send`，维护 `pcb` / `is_connected` / `link_failed`。
- **tcp_server**：监听端口，接受连接后回调业务处理；`tcp_server_init` / `tcp_server_send` 内部持 lwIP core 锁。
- RX/TX 缓冲走环形 FIFO（`CONFIG_TCP_CLIENT_RX_BUFFER_SIZE` / `..._TX_BUFFER_SIZE`，默认均 1024）。
- **线程模型**：`NO_SYS=1` 单线程；`NO_SYS=0` 下 `tcp_client` / `tcp_server` 的调用点内部 `LOCK_TCPIP_CORE()`，其余包装层（MQTT/HTTP）需上层串行化。完整规则见 [net/README.md](../../net/README.md)。

### 4.3 transport_glue — core 库传输适配

- 实现 FreeRTOS core 库（coreMQTT / coreHTTP）的 `TransportInterface_t`。
- 把 `send` / `recv` 函数指针映射到 tcp_client 的 FIFO 读写。
- MQTT 与 HTTP 包装层共用此传输层。

### 4.4 pppif — PPP 网卡

- 实现 lwIP `netif` 适配，对接 PPP 链路。

### 4.5 usbethif — USB Device 虚拟网卡

- 实现 lwIP `netif` 适配，经 VFS 的 `mt-usb-cdc-ecm` 节点（内置 TinyUSB ECM/RNDIS/NCM 后端）收发二层帧：`usb_ethif_init_device()` + `usb_ethif_poll()`。
- 本机 MAC 来自设备树 `mac-addr`；`linkoutput` 支持链式 pbuf 拼包发送。

---

## 5. Kconfig 集成

| 配置项 | 说明 |
| :--- | :--- |
| `CONFIG_LWIP` | lwIP 总开关（默认 `n`） |
| `CONFIG_NET_MQTT_USE_COREMQTT` | MQTT 使用 coreMQTT 后端（默认 `n`） |
| `CONFIG_MQTT_NET_BUFFER_SIZE` | MQTT 收发共享缓冲大小（默认 2048） |
| `CONFIG_TCP_CLIENT_RX_BUFFER_SIZE` | TCP 客户端 RX FIFO 大小（默认 1024） |
| `CONFIG_TCP_CLIENT_TX_BUFFER_SIZE` | TCP 客户端 TX FIFO 大小（默认 1024） |
| `CONFIG_HTTP_REQUEST_BUFFER_SIZE` / `..._RESPONSE_BUFFER_SIZE` | HTTP 请求头 / 响应缓冲（默认 512 / 2048） |
| `CONFIG_HTTPS_REQUEST_BUFFER_SIZE` / `..._RESPONSE_BUFFER_SIZE` | HTTPS 请求头 / 响应缓冲（默认 512 / 2048） |
| `CONFIG_TLS_CLIENT_RX_BUFFER_SIZE` / `..._TX_BUFFER_SIZE` | TLS 解密后 RX / 待加密 TX 缓冲（默认 2048） |
| `CONFIG_MQTTS_NET_BUFFER_SIZE` | MQTTS coreMQTT 收发共享缓冲（默认 2048） |
| `CONFIG_MQTT_BROKER_PACKET_BUFFER_SIZE` | MQTT broker 每会话报文缓冲（默认 1024） |
| `CONFIG_USB_NET_MAC0` ~ `MAC5` | USB 复合设备描述符缺省 MAC（板级/设备树 `mac-addr` 可覆盖） |

---

## 6. 设计决策

| 决策 | 理由 |
| :--- | :--- |
| MQTT 走 coreMQTT v5 薄包装而非自研 | 成熟库，减少维护成本；自研 1057 行状态机替换为薄包装 |
| 传输层统一 transport_glue | coreMQTT / coreHTTP 共用 `TransportInterface_t`，一份适配零重复 |
| 单缓冲设计（MQTT） | coreMQTT v5 `MQTT_Init` 只接受一块缓冲，无法拆分 TX/RX |
| `NET_*` 错误码独立于 lwIP `err_t` | 上层协议与底层网络栈解耦，换后端（如 altcp_tls）不影响业务 |
| 加密通道不走 transport_glue | mqtts / https 由各自包装层直接基于 lwIP `altcp_tls` 封装，保持传输层纯粹 |
| 标识符全名化 | `mqtt_context`、`network_context`、`body_length`，禁止缩写 |

---

## 7. 扩展网络模块（TLS / HTTP / HTTPS / MQTTS / MQTT Broker）

网络层除基础 TCP / PPP / USB 网卡 / MQTT 客户端外，还提供以下扩展模块（配置项已统一写入根 `Kconfig.mini_tree` 的 `if LWIP` 段，不再有单独的本地 Kconfig 文件；**所有扩展开关默认全部关闭**，构建脚本由 `net/CMakeLists.txt` 接入）：

| 配置项 | 默认 | 说明 |
|---|---|---|
| `CONFIG_LWIP_ALTCP` / `_TLS` / `_TLS_MBEDTLS` | `n` | altcp / altcp_tls / mbedTLS 后端，TLS 与 MQTTS 依赖 |
| `CONFIG_NET_HTTP_USE_COREHTTP` | `n` | 编入 HTTP/HTTPS 客户端与 coreHTTP |
| `CONFIG_NET_MQTTS_USE_COREMQTT` | `n` | 编入 MQTTS 客户端（还需 `NET_MQTT_USE_COREMQTT=y`） |
| `CONFIG_MQTT_BROKER_*` | 16 / 64 / 2 | Broker 订阅表、主题长度、Keep-Alive 因子（随 Broker 启用生效） |

- **TLS 客户端通道 (`net/port/tls/tls_client.c`)**：基于 lwIP `altcp_tls`（mbedTLS 后端），静态 RX/TX 缓冲，`mbedtls_hardware_poll()` 为弱符号占位置换、`MBEDTLS_PLATFORM_TIME_ALT` 接 `mini_time_ms()/1000`。
- **HTTP / HTTPS 客户端 (`net/port/http/http_client.c`, `net/port/https/https_client.c`)**：coreHTTP v3 薄包装，支持 keep-alive；明文走 `transport_glue`，HTTPS 直连 `tls_client`。
- **MQTT-S 客户端 (`net/port/mqtts/mqtts_client.c`)**：coreMQTT v5 + `tls_client_context` 直连 `altcp_tls`，复用 `port/mqtt/core_mqtt_config.h`。
- **MQTT Broker (`net/port/mqtt_broker/mqtt_broker.c`)**：基于 `tcp_server` 会话表的轻量明文 Broker（支持 3.1.1 / 5.0、QoS 0/1、`+`/`#` 通配符）。
- **上板须知**：量产须强覆盖 `mbedtls_hardware_poll()` 硬件 RNG；调试无 RTC 时证书 CA 可传 `NULL`；公网证书链需保证 `CONFIG_TLS_CONTENT_LEN`（默认 2048）与 `TCP_WND >= 本值`。

---

## 相关文档

- [architecture.md](architecture.md) · [ecosystem.md](ecosystem.md) · [file_index.md](file_index.md)
- [usb_tusb_port.md](usb_tusb_port.md) · [driver_guide.md](driver_guide.md)
