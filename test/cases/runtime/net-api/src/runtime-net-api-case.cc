/**
 * @file runtime-net-api-case.cc
 * @brief Phase 18: TCP 客户端 API 契约 + lwIP loopback 收发回环
 * @note  板级没有以太网 MAC（Renode 的 stm32h743.repl 也没有 ETH 模型，net/port 下
 *        也没有 ethernetif 驱动），因此真实网卡路径不可用。这里走 lwIP 的 loopif：
 *        固件内部起一个 TCP echo server，再用 tcp_client 连 127.0.0.1，真实走一遍
 *        tcp_new/bind/listen/accept → connect → send → recv 全链路。
 *        需要 CONFIG_LWIP=y 且 CONFIG_SYS=y（NO_SYS=1，裸机轮询）。
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "runtime-net-api-case.hh"

#include "config.h"

#if defined(CONFIG_LWIP)
#include "lwip/err.h"
#include "lwip/init.h"
#include "lwip/ip_addr.h"
#include "lwip/netif.h"
#include "lwip/pbuf.h"
#include "lwip/tcp.h"
#include "lwip/sys.h"
#include "lwip/timeouts.h"
#include "lwip/tcpip.h"
#include "mini_time.h"
#include "port/tcp/tcp_client.h"

#include <cstdint>
#include <cstring>

/* netif_add 的 init 回调必须是 C linkage; 输出走 lwIP 的 loop_output */
extern "C" err_t loopback_netif_init(struct netif* n);
extern "C" err_t loopback_output(struct netif* n, struct pbuf* p, const ip4_addr_t* addr);

namespace
{
    constexpr std::uint16_t kEchoPort = 7u;
    constexpr std::uint32_t kPollMax  = 200u;

    struct netif    g_loopif{};
    struct tcp_pcb* g_listen_pcb    = nullptr;
    struct tcp_pcb* g_conn_pcb      = nullptr;
    volatile std::uint32_t g_echo_rx = 0u;
    volatile std::uint32_t g_echo_tx = 0u;

    err_t echo_recv(void* arg, struct tcp_pcb* tpcb, struct pbuf* p, err_t err) noexcept
    {
        (void)arg;
        (void)err;

        if (p == nullptr)
        {
            /* 对端关闭 */
            tcp_close(tpcb);
            g_conn_pcb = nullptr;
            return ERR_OK;
        }

        g_echo_rx += p->tot_len;

        /* 必须确认收到: 否则接收窗口不释放, NO_SYS=0 下会卡住对端 */
        tcp_recved(tpcb, p->tot_len);

        /* 原样回写: 只回第一个 pbuf 段 (本用例报文很小, 单段即可),
         * 用 p->len 而不是 tot_len —— 链式 pbuf 下 tot_len 会越过 payload 读坏内存。 */
        if (tcp_write(tpcb, p->payload, p->len, TCP_WRITE_FLAG_COPY) == ERR_OK)
        {
            (void)tcp_output(tpcb);
            g_echo_tx += p->len;
        }

        (void)pbuf_free(p);
        return ERR_OK;
    }

    err_t echo_accept(void* arg, struct tcp_pcb* newpcb, err_t err) noexcept
    {
        (void)arg;
        (void)err;

        g_conn_pcb = newpcb;
        tcp_recv(newpcb, echo_recv);
        return ERR_OK;
    }

    extern "C" err_t loopback_netif_init(struct netif* n)
    {
        n->name[0] = 'l';
        n->name[1] = 'o';
        n->mtu     = 1500;
        n->flags |= NETIF_FLAG_LINK_UP;
        n->output = loopback_output;
        return ERR_OK;
    }

    extern "C" err_t loopback_output(struct netif* n, struct pbuf* p, const ip4_addr_t* addr)
    {
        (void)addr;
        return netif_loop_output(n, p);
    }

    /* NO_SYS=1: 定时器与 loopif 收包靠主循环推进;
     * NO_SYS=0: tcpip 线程自己推进, 主线程只让出 CPU。 */
    void net_pump(struct tcp_client_context* ctx) noexcept
    {
#if defined(CONFIG_SYS)
        sys_check_timeouts();
        (void)netif_poll(&g_loopif);

        if (ctx != nullptr)
            (void)tcp_client_poll_send(ctx);
#else
        (void)ctx;
        sys_msleep(1);
#endif
    }
} // namespace
#endif

namespace test
{
    class RuntimeNetApiCase final : public TestCase
    {
    public:
        // clang-format off
        std::uint8_t id() const noexcept override { return 18u; }
        const char *tag() const noexcept override { return "net-api"; }
        const char *title() const noexcept override { return "TCP Client API + loopback echo"; }
        CaseGroup group() const noexcept override { return CaseGroup::Runtime; }
        // clang-format on

        void run() override
        {
#if defined(CONFIG_LWIP) && defined(CONFIG_SYS)
            api_contract();
            loopback_echo();
#elif defined(CONFIG_LWIP)
            api_contract();
            loopback_echo();
#else
            check("net: lwIP disabled in this config, skipped", true);
#endif
        }

    private:
#if defined(CONFIG_LWIP)
        void api_contract()
        {
            static struct tcp_client_context ctx{};
            std::uint16_t             sent = 0u;
            std::uint16_t             got  = 0u;
            std::uint8_t              buf[8]{};

            tcp_client_options opt {};
            opt.host = "127.0.0.1";
            opt.port = 80u;

            check("net: null ctx rejected", tcp_client_start(nullptr, &opt) == ERR_ARG);
            check("net: null ip rejected",
                  tcp_client_start(&ctx, nullptr) == ERR_ARG);
            tcp_client_options opt_no_port {};
            opt_no_port.host = "127.0.0.1";
            opt_no_port.port = 0u;

            check("net: port 0 rejected",
                  tcp_client_start(&ctx, &opt_no_port) == ERR_ARG);
            tcp_client_options opt_bad_ip {};
            opt_bad_ip.host = "not-an-ip";
            opt_bad_ip.port = 80u;

            check("net: malformed ip rejected",
                  tcp_client_start(&ctx, &opt_bad_ip) == ERR_ARG);
            tcp_client_options opt_empty {};
            opt_empty.host = "";
            opt_empty.port = 80u;

            check("net: empty ip rejected", tcp_client_start(&ctx, &opt_empty) == ERR_ARG);

            check("net: send null ctx rejected", tcp_client_send(nullptr, buf, 1u, &sent) == ERR_ARG);
            check("net: read null ctx rejected", tcp_client_read(nullptr, buf, 1u, &got) == ERR_ARG);
            check("net: ctx idle before connect", ctx.is_connected == false);
        }
#endif

#if defined(CONFIG_LWIP)
        void loopback_echo()
        {
            ip_addr_t ip{};

            IP4_ADDR(&ip, 127, 0, 0, 1);

#if defined(CONFIG_SYS)
            lwip_init();
#else
            static bool s_tcpip_inited = false;

            if (!s_tcpip_inited)
            {
                tcpip_init(nullptr, nullptr); /* 内部完成 lwip_init */
                s_tcpip_inited = true;
            }
#endif

            ip_addr_t mask{};
            ip_addr_t gw{};
            IP4_ADDR(&mask, 255, 0, 0, 0);
            IP4_ADDR(&gw, 127, 0, 0, 1);

            struct netif* n = netif_add(&g_loopif, &ip, &mask, &gw, nullptr,
                                        loopback_netif_init, ip_input);
            check("net: loopif added", n == &g_loopif);
            if (n == nullptr)
                return;

            netif_set_up(&g_loopif);
            netif_set_link_up(&g_loopif);

            /* echo server: 127.0.0.1:7 */
            g_listen_pcb = tcp_new();
            check("net: server pcb allocated", g_listen_pcb != nullptr);
            if (g_listen_pcb == nullptr)
                return;

            check("net: server bind", tcp_bind(g_listen_pcb, &ip, kEchoPort) == ERR_OK);

            g_listen_pcb = tcp_listen(g_listen_pcb);
            check("net: server listening", g_listen_pcb != nullptr);
            if (g_listen_pcb == nullptr)
                return;

            tcp_accept(g_listen_pcb, echo_accept);

#if !defined(CONFIG_SYS)
            UNLOCK_TCPIP_CORE();
#endif

            /* 客户端连接 127.0.0.1:7 (context 含 2KB+ FIFO, 放静态区避免爆任务栈) */
            static struct tcp_client_context ctx{};
            g_echo_rx = 0u;
            g_echo_tx = 0u;

            tcp_client_options opt {};
            opt.host = "127.0.0.1";
            opt.port = kEchoPort;

            check("net: client connect initiated",
                  tcp_client_start(&ctx, &opt) == ERR_OK);

            for (std::uint32_t i = 0u; (i < kPollMax) && (ctx.is_connected == false); ++i)
            {
                net_pump(&ctx);
            }
            check("net: client connected", ctx.is_connected == true);
            if (ctx.is_connected == false)
                return;

            /* 发送并等待 echo 回来 */
            const char*   msg  = "hello-lo";
            std::uint16_t sent = 0u;
            check("net: client send",
                  tcp_client_send(&ctx, msg, 8u, &sent) == ERR_OK && sent == 8u);

            for (std::uint32_t i = 0u; (i < kPollMax) && (g_echo_rx < 8u); ++i)
            {
                net_pump(&ctx);
            }
            check_eq("net: server received 8 bytes", g_echo_rx, 8u);
            check_eq("net: server echoed 8 bytes", g_echo_tx, 8u);

            /* 客户端读回 */
            std::uint8_t  buf[16]{};
            std::uint16_t got = 0u;

            for (std::uint32_t i = 0u; (i < kPollMax) && (got == 0u); ++i)
            {
                net_pump(&ctx);
                (void)tcp_client_read(&ctx, buf, sizeof(buf), &got);
            }
            check_eq("net: client read 8 bytes", got, 8u);

            bool same = (got == 8u) && (std::memcmp(buf, msg, 8u) == 0);
            check("net: echo payload matches", same);

            /* 收尾: 断连 + 关监听, 避免影响后续用例 */
            tcp_client_stop(&ctx);

            if (g_conn_pcb != nullptr)
            {
                tcp_close(g_conn_pcb);
                g_conn_pcb = nullptr;
            }
            if (g_listen_pcb != nullptr)
            {
                tcp_close(g_listen_pcb);
                g_listen_pcb = nullptr;
            }

            check("net: teardown clean", ctx.is_connected == false);
        }
#endif
    };

    TestCase& runtime_net_api_case() noexcept
    {
        static RuntimeNetApiCase s_case;
        return s_case;
    }
} // namespace test
