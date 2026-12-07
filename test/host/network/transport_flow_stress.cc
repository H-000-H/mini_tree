/**
 * @file transport_flow_stress.cc
 * @brief 网络流量控制本机强压：transport_glue 的 TX 背压 / RX 等待 / 链路状态
 * @note  编译真实 net/port/transport_glue/transport_glue.c 与真实施工 FIFO，
 *        用 host 侧 tcp_client 桩对接真实 fifo_uni_spsc，不依赖 lwIP / 网卡。
 *        - TX FIFO 满：write 必须等待，最终超时 NET_ERR_TIMEOUT
 *        - 并发排空：write 在消费者持续取走时不得丢字节
 *        - RX 空：recv_timeout=0 立即返回 0；=N 等待约 N ms
 *        - 链路断开：读写立即 NET_ERR_CONN
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "transport_glue.h"
#include "buffer.h"
#include "lwip/err.h"
#include "mini_time.h"

#include "check.hh"

#include <atomic>
#include <chrono>
#include <cstring>
#include <future>
#include <thread>
#include <vector>

using hosttest::check;
using hosttest::check_val;

extern "C" {

/* ---- tcp_client 桩：把 send/read 直接接到真实 fifo_uni_spsc ---- */

int tcp_client_start(struct tcp_client_context* ctx, const struct tcp_client_options* opt)
{
	if (!ctx || !opt)
		return -1;
	ctx->is_connected = true;
	ctx->pcb	  = (struct tcp_pcb*)1;
	return ERR_OK;
}

void tcp_client_stop(struct tcp_client_context* ctx)
{
	if (!ctx)
		return;
	ctx->is_connected = false;
	ctx->pcb	  = nullptr;
}

int tcp_client_send(struct tcp_client_context* ctx, const void* data, uint16_t len,
		    uint16_t* sent_len)
{
	uint16_t actual = 0;
	int	 ret;

	if (!ctx || !data || !sent_len)
		return -1;
	if (!ctx->is_connected)
		return ERR_CONN;

	ret	= fifo_uni_write_block(&ctx->tx_fifo, data, len, &actual);
	*sent_len = (ret == BUFF_OK) ? actual : 0;
	return ERR_OK;
}

int tcp_client_read(struct tcp_client_context* ctx, void* buf, uint16_t len, uint16_t* recv_len)
{
	uint16_t actual = 0;
	int	 ret;

	if (!ctx || !buf || !recv_len)
		return -1;
	if (!ctx->is_connected)
		return ERR_CONN;

	ret	  = fifo_uni_read_block(&ctx->rx_fifo, buf, len, &actual);
	*recv_len = (ret == BUFF_OK) ? actual : 0;
	return ERR_OK;
}

int tcp_client_poll_send(struct tcp_client_context* ctx)
{
	(void)ctx;
	return ERR_OK;
}

void sys_check_timeouts(void)
{
}

} /* extern "C" */

namespace
{
void init_ctx(struct tcp_client_context* ctx, bool connected = true)
{
	std::memset(ctx, 0, sizeof(*ctx));
	fifo_uni_init(&ctx->tx_fifo, ctx->tx_buffer, 1, TCP_CLIENT_TX_BUFFER_SIZE);
	fifo_uni_init(&ctx->rx_fifo, ctx->rx_buffer, 1, TCP_CLIENT_RX_BUFFER_SIZE);
	ctx->is_connected = connected;
	ctx->pcb	  = connected ? (struct tcp_pcb*)1 : nullptr;
}

template <typename T>
T wait_value(const char* what, std::future<T>&& fut, int timeout_ms)
{
	if (fut.wait_for(std::chrono::milliseconds(timeout_ms)) != std::future_status::ready) {
		std::printf("[FAIL] %s: timed out (%d ms)\n", what, timeout_ms);
		std::fflush(stdout);
		std::_Exit(1);
	}
	return fut.get();
}

void test_arg_and_link()
{
	struct tcp_client_context ctx;
	struct NetworkContext	 net;
	const char		 buf[4] = { 1, 2, 3, 4 };
	std::size_t		 got	= 0;

	init_ctx(&ctx);
	net.tcp_client	   = &ctx;
	net.recv_timeout_ms = 0;

	check_val("connect NULL ctx", network_transport_connect(nullptr, "1.1.1.1", 80),
		  NET_ERR_INVAL);
	check_val("connect NULL ip", network_transport_connect(&net, nullptr, 80), NET_ERR_INVAL);
	check_val("connect port 0", network_transport_connect(&net, "1.1.1.1", 0), NET_ERR_INVAL);
	check_val("disconnect NULL", network_transport_disconnect(nullptr), NET_ERR_INVAL);
	check_val("write NULL ctx", network_transport_write(nullptr, buf, 4), NET_ERR_INVAL);
	check_val("write NULL buf", network_transport_write(&net, nullptr, 4), NET_ERR_INVAL);
	check_val("write len 0", network_transport_write(&net, buf, 0), NET_ERR_INVAL);
	check_val("read NULL buf", network_transport_read(&net, nullptr, 4, &got), NET_ERR_INVAL);
	check_val("read NULL out", network_transport_read(&net, (void*)buf, 4, nullptr),
		  NET_ERR_INVAL);
	check_val("read len 0", network_transport_read(&net, (void*)buf, 0, &got), NET_ERR_INVAL);

	check_val("connect ok", network_transport_connect(&net, "127.0.0.1", 1883), NET_OK);
	check("is_connected true", network_transport_is_connected(&net));
	check("link not failed", !network_transport_link_failed(&net));

	check_val("disconnect ok", network_transport_disconnect(&net), NET_OK);
	check("is_connected false", !network_transport_is_connected(&net));
	check("link failed after stop", network_transport_link_failed(&net));
}

void test_tx_success_and_conflict()
{
	struct tcp_client_context ctx;
	struct NetworkContext	 net;
	const char		 msg[] = "hello";
	std::uint8_t		 out[16];
	std::uint16_t		 got = 0;
	uint16_t		 count = 0;

	init_ctx(&ctx);
	net.tcp_client	   = &ctx;
	net.recv_timeout_ms = 0;

	check_val("tx write small", network_transport_write(&net, msg, 5), NET_OK);
	fifo_uni_get_count(&ctx.tx_fifo, &count);
	check_val("tx fifo holds 5", count, 5);
	check_val("tx fifo readback", fifo_uni_read_block(&ctx.tx_fifo, out, sizeof(out), &got),
		  BUFF_OK);
	check_val("tx fifo readback len", got, 5);
	check("tx fifo readback data", std::memcmp(out, msg, 5) == 0);

	ctx.is_connected = false;
	check_val("tx when link down", network_transport_write(&net, msg, 5), NET_ERR_CONN);
	check_val("send adapter link down", network_transport_send(&net, msg, 5), -1);
	ctx.is_connected = true;
	check_val("send adapter ok", network_transport_send(&net, msg, 5), 5);
}

void test_tx_backpressure_timeout()
{
	struct tcp_client_context ctx;
	struct NetworkContext	 net;
	std::uint16_t		 actual = 0;
	std::uint8_t		 full[TCP_CLIENT_TX_BUFFER_SIZE];
	std::uint32_t		 t0;
	std::uint32_t		 elapsed;
	int			 ret;

	std::memset(full, 0x5A, sizeof(full));
	init_ctx(&ctx);
	net.tcp_client	   = &ctx;
	net.recv_timeout_ms = 0;

	check_val("prefill tx fifo",
		  fifo_uni_write_block(&ctx.tx_fifo, full, TCP_CLIENT_TX_BUFFER_SIZE, &actual),
		  BUFF_OK);
	check_val("prefill actual", actual, TCP_CLIENT_TX_BUFFER_SIZE);

	t0	= mini_time_ms();
	ret	= network_transport_write(&net, full, 1);
	elapsed = mini_time_ms() - t0;

	check_val("tx full -> timeout", ret, NET_ERR_TIMEOUT);
	check("tx timeout waited ~5s", elapsed >= 4000u);
	std::printf("  tx backpressure timeout: %u ms\n", elapsed);
}

void test_tx_concurrent_drain()
{
	constexpr std::uint32_t kTotal = 1024u * 1024u;
	constexpr std::uint32_t kChunk = 64u * 1024u;
	struct tcp_client_context ctx;
	struct NetworkContext	 net;
	std::atomic<bool>	 ok{ true };

	init_ctx(&ctx);
	net.tcp_client	   = &ctx;
	net.recv_timeout_ms = 0;

	auto drainer = std::async(std::launch::async, [&ctx, &ok] {
		std::uint8_t  buf[4096];
		std::uint32_t total = 0;

		while (total < kTotal) {
			std::uint16_t got = 0;
			int	      r = fifo_uni_read_block(&ctx.tx_fifo, buf, sizeof(buf), &got);
			(void)r;
			if (got == 0) {
				std::this_thread::yield();
				continue;
			}
			for (std::uint16_t i = 0; i < got; ++i)
				if (buf[i] != (std::uint8_t)((total + i) & 0xFFu))
					ok.store(false);
			total += got;
		}
		return total;
	});

	auto writer = std::async(std::launch::async, [&net, &ok] {
		std::vector<std::uint8_t> buf(kChunk);

		for (std::uint32_t off = 0; off < kTotal; off += kChunk) {
			for (std::uint32_t i = 0; i < kChunk; ++i)
				buf[i] = (std::uint8_t)((off + i) & 0xFFu);
			if (network_transport_write(&net, buf.data(), buf.size()) != NET_OK)
				ok.store(false);
		}
	});

	wait_value("concurrent writer", std::move(writer), 30000);
	std::uint32_t drained = wait_value("concurrent drainer", std::move(drainer), 30000);
	check_val("concurrent drained bytes", drained, kTotal);
	check("concurrent tx data integrity", ok.load());
}

void test_rx_flow()
{
	struct tcp_client_context ctx;
	struct NetworkContext	 net;
	std::uint8_t		 buf[32];
	std::size_t		 got = 123;
	std::uint32_t		 t0, elapsed;
	std::uint16_t		 actual = 0;
	const char		 payload[] = "rx-data";

	init_ctx(&ctx);
	net.tcp_client	   = &ctx;
	net.recv_timeout_ms = 0;

	check_val("rx empty immediate", network_transport_read(&net, buf, sizeof(buf), &got),
		  NET_OK);
	check_val("rx empty got 0", got, 0);
	check_val("recv adapter empty", network_transport_recv(&net, buf, sizeof(buf)), 0);

	check_val("rx push",
		  fifo_uni_write_block(&ctx.rx_fifo, payload, sizeof(payload) - 1u, &actual),
		  BUFF_OK);
	check_val("rx push actual", actual, sizeof(payload) - 1u);
	check_val("rx read", network_transport_read(&net, buf, sizeof(buf), &got), NET_OK);
	check_val("rx read len", got, sizeof(payload) - 1u);
	check("rx read data", std::memcmp(buf, payload, sizeof(payload) - 1u) == 0);

	got			= 99;
	net.recv_timeout_ms	= 20;
	t0			= mini_time_ms();
	check_val("rx timeout read",
		  network_transport_read(&net, buf, sizeof(buf), &got), NET_OK);
	elapsed = mini_time_ms() - t0;
	check_val("rx timeout got 0", got, 0);
	check("rx waited ~20ms", elapsed >= 15u);

	ctx.is_connected = false;
	check_val("rx link down", network_transport_read(&net, buf, sizeof(buf), &got),
		  NET_ERR_CONN);
	check_val("recv adapter link down", network_transport_recv(&net, buf, sizeof(buf)), -1);
}
} // namespace

int main()
{
	std::printf("== network transport flow-control host stress ==\n");
	test_arg_and_link();
	test_tx_success_and_conflict();
	test_tx_backpressure_timeout();
	test_tx_concurrent_drain();
	test_rx_flow();
	return hosttest::summary("net-flow");
}
