/**
 * @file transport_glue.c
 * @author H-000-H
 * @brief coreMQTT / coreHTTP 共享传输胶水层实现
 * @note  write 写入底层通道 TX FIFO (满则让出调度等待), read 从 RX FIFO 取 (无数据按
 * recv_timeout_ms 轮询)
 * @note  裸机协作式调度: 等待均用 mini_delay_ms(1) 让出, 给网卡收包泵任务推进协议栈的机会
 * @note  末尾 send/recv 是把 NET_* 错误码翻译为 core 库字节数契约的薄适配
 * @copyright SPDX-License-Identifier: Apache-2.0
 */
#include "transport_glue.h"

#include "compiler_compat.h"
#include "lwip/err.h"
#include "lwip/netif.h"
#include "lwip/timeouts.h"
#include "mini_time.h"
#include "system_log.h"
#include <stdbool.h>

static const char *const tag = "transport_glue";

/* -------------------------------------------------------------------------- */
/* 建连 / 断连 / 链路状态                                                     */
/* -------------------------------------------------------------------------- */
int network_transport_connect(struct NetworkContext *context, const char *server_ip, uint16_t port)
{
	if (context == NULL || context->tcp_client == NULL || server_ip == NULL || port == 0U)
		return NET_ERR_INVAL;

	struct tcp_client_options opt = {
		.host		    = server_ip,
		.port		    = port,
		.connect_timeout_ms = 0U,
		.recv_timeout_ms    = context->recv_timeout_ms,
	};

	err_t err = tcp_client_start(context->tcp_client, &opt);
	return (err == ERR_OK) ? NET_OK : NET_ERR_CONN;
}

int network_transport_disconnect(struct NetworkContext *context)
{
	if (context == NULL || context->tcp_client == NULL)
		return NET_ERR_INVAL;

	tcp_client_stop(context->tcp_client);
	return NET_OK;
}

bool network_transport_is_connected(const struct NetworkContext *context)
{
	return (context != NULL) && (context->tcp_client != NULL) &&
	       context->tcp_client->is_connected;
}

bool network_transport_link_failed(const struct NetworkContext *context)
{
	if (context == NULL || context->tcp_client == NULL)
		return true;
	/* err 回调已置空控制块且未连上: 建连失败 */
	return (context->tcp_client->pcb == NULL) && !context->tcp_client->is_connected;
}

/* -------------------------------------------------------------------------- */
/* 收发                                                                       */
/* -------------------------------------------------------------------------- */
int network_transport_write(struct NetworkContext *context, const void *buffer, size_t length)
{
	if (context == NULL || context->tcp_client == NULL || buffer == NULL || length == 0U)
		return NET_ERR_INVAL;

	struct tcp_client_context *tcp_client = context->tcp_client;
	const uint8_t		  *data	      = (const uint8_t *)buffer;
	size_t			   remaining  = length;
	uint32_t		   start_ms   = mini_time_ms();

	while (remaining > 0U) {
		if (!tcp_client->is_connected) {
			MT_LOG_WARN(tag, "write aborted, link down");
			return NET_ERR_CONN;
		}

		uint16_t chunk	 = (remaining > UINT16_MAX) ? UINT16_MAX : (uint16_t)remaining;
		uint16_t written = 0;

		if (tcp_client_send(tcp_client, data, chunk, &written) == ERR_CONN)
			return NET_ERR_CONN;
		data += written;
		remaining -= written;

		if (written == 0U) {
			/* TX FIFO 满: 让出调度等待窗口释放 */
			if ((mini_time_ms() - start_ms) >= NETWORK_TRANSPORT_TX_TIMEOUT_MS) {
				MT_LOG_ERROR(tag, "write timeout, fifo full");
				return NET_ERR_TIMEOUT;
			}
			mini_delay_ms(1);
		}
	}

	return NET_OK;
}

/* 平台空闲钩子: 阻塞式收发的等待循环里调用。
 *
 * 为什么需要它: coreHTTP / coreMQTT 的同步 API 会一直等到 recv 返回数据,
 * 而 NO_SYS=1 下协议栈和网卡都要靠主循环推进。若等待期间不推进, 响应永远
 * 进不了 FIFO (实测 MQTT 报 CONNACK MQTTNoDataAvailable、HTTPS 报
 * totalReceived=0)。
 *
 * 默认实现(裸机通用): 推进 lwIP 定时器与各 netif 的挂起收发。
 * 具体平台(host TAP/AF_PACKET、裸机 PPP/以太网驱动)可以覆盖这个弱符号,
 * 在实现里补上自己的收包轮询。 */
__attribute__((weak)) void network_transport_idle(void)
{
    sys_check_timeouts();
#if defined(ENABLE_LOOPBACK) && ENABLE_LOOPBACK
    for (struct netif *n = netif_list; n != NULL; n = n->next)
        netif_poll(n);
#endif
}

int network_transport_read(struct NetworkContext *context, void *buffer, size_t length,
			   size_t *read_length)
{
	if (context == NULL || context->tcp_client == NULL || buffer == NULL || length == 0U ||
	    read_length == NULL)
		return NET_ERR_INVAL;

	struct tcp_client_context *tcp_client = context->tcp_client;
	uint32_t		   start_ms   = mini_time_ms();

	for (;;) {
		uint16_t want = (length > UINT16_MAX) ? UINT16_MAX : (uint16_t)length;
		uint16_t got  = 0;

		if (tcp_client_read(tcp_client, buffer, want, &got) == ERR_CONN)
			return NET_ERR_CONN;

		if (got > 0U) {
			*read_length = got;
			return NET_OK;
		}

		/* FIFO 空: 链路已断则报错, 否则按超时策略等待 */
		if (!tcp_client->is_connected)
			return NET_ERR_CONN;

		*read_length = 0U;
		if (context->recv_timeout_ms == 0U)
			return NET_OK;
		if ((mini_time_ms() - start_ms) >= context->recv_timeout_ms)
			return NET_OK;
		network_transport_idle();
		mini_delay_ms(1);
	}
}

/* -------------------------------------------------------------------------- */
/* core 库 TransportSend_t / TransportRecv_t 签名适配                        */
/* -------------------------------------------------------------------------- */
int32_t network_transport_send(struct NetworkContext *context, const void *buffer, size_t length)
{
	int err = network_transport_write(context, buffer, length);
	if (err != NET_OK)
		return -1;
	return (int32_t)length;
}

int32_t network_transport_recv(struct NetworkContext *context, void *buffer, size_t length)
{
	size_t read_length = 0;
	int    err	   = network_transport_read(context, buffer, length, &read_length);
	if (err != NET_OK)
		return -1;
	return (int32_t)read_length;
}
