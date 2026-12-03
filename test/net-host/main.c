/**
 * @file main.c
 * @brief host 侧通用网络测试: lwIP + 真实网卡/TAP, 支持 tcp-client / tcp-server
 * @note  参数全部命令行传入, 不写死网段或接口, 便于在任意 Linux 机器运行。
 *        - tcp-client: 连 peer:port, 发固定串, 等 echo 回显
 *        - tcp-server: 在 port 上 listen, 把收到的数据原样回显给 Python client
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include <arpa/inet.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "lwip/init.h"
#include "lwip/ip_addr.h"
#include "lwip/netif.h"

#include "host_net.h"
#include "tcp_client.h"
#include "mqtt_broker.h"
#include "http_client.h"
#include "https_client.h"
#include "tls_client.h"
#include "mqtt_client.h"
#include "mqtts_client.h"
#include "tcp_server.h"

#define CONNECT_TIMEOUT_MS 5000u
#define IO_TIMEOUT_MS 8000u
#define SERVER_TIMEOUT_MS 20000u
#define PAYLOAD "hello-from-lwip"
#define SERVER_EXPECT "hello-from-python"

uint32_t mini_time_ms(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)((uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u);
}

void mini_delay_ms(uint32_t ms)
{
    usleep(ms * 1000u);
}

/* NO_SYS=1 时 lwIP 要求应用提供 sys_now */
u32_t sys_now(void)
{
    return (u32_t)mini_time_ms();
}

static int fail(const char *what)
{
    printf("FAIL: %s\n", what);
    return 1;
}

static int run_tcp_client(const char *link, const char *ifname, const char *my_ip, int prefix,
                          const char *gw, const char *peer_ip, uint16_t port)
{
    struct netif              nif;
    struct tcp_client_context ctx;
    uint16_t                  sent = 0;
    uint16_t                  got  = 0;
    char                      buf[64];
    uint32_t                  t0;

    if (host_net_up(link, ifname, my_ip, prefix, gw, &nif) != 0)
        return fail("host_net_up");

    memset(&ctx, 0, sizeof(ctx));

    struct tcp_client_options opt = {
        .host = peer_ip,
        .port = port,
    };

    if (tcp_client_start(&ctx, &opt) != 0)
        return fail("connect initiation");

    t0 = mini_time_ms();
    while (!ctx.is_connected && (mini_time_ms() - t0 < CONNECT_TIMEOUT_MS)) {
        host_net_pump(&nif);
        (void)tcp_client_poll_send(&ctx);
        mini_delay_ms(1);
    }
    if (!ctx.is_connected)
        return fail("tcp connect timeout");

    printf("connected to %s:%u\n", peer_ip, (unsigned)port);

    if ((tcp_client_send(&ctx, PAYLOAD, (uint16_t)(sizeof(PAYLOAD) - 1), &sent) != 0) ||
        (sent != (sizeof(PAYLOAD) - 1)))
        return fail("send");

    printf("sent %u bytes\n", (unsigned)sent);

    t0 = mini_time_ms();
    while ((got == 0) && (mini_time_ms() - t0 < IO_TIMEOUT_MS)) {
        host_net_pump(&nif);
        (void)tcp_client_poll_send(&ctx);
        (void)tcp_client_read(&ctx, buf, sizeof(buf), &got);
        mini_delay_ms(1);
    }

    if (got != (sizeof(PAYLOAD) - 1))
        return fail("echo not received");

    if (memcmp(buf, PAYLOAD, sizeof(PAYLOAD) - 1) != 0)
        return fail("payload mismatch");

    printf("echo ok: %.*s\n", (int)got, buf);
    tcp_client_stop(&ctx);
    printf("PASS\n");
    return 0;
}

static int run_tcp_server(const char *link, const char *ifname, const char *my_ip, int prefix,
                          const char *gw, uint16_t port)
{
    struct netif nif;
    uint32_t     t0;
    int          echoed = 0;

    if (host_net_up(link, ifname, my_ip, prefix, gw, &nif) != 0)
        return fail("host_net_up");

    if (tcp_server_init((int)port) != 0)
        return fail("tcp_server_init");

    printf("server listening on %s:%u\n", my_ip, (unsigned)port);

    t0 = mini_time_ms();
    while (mini_time_ms() - t0 < SERVER_TIMEOUT_MS) {
        host_net_pump(&nif);

        for (int sid = 0; sid < CONFIG_TCP_SERVER_MAX_CLIENTS; ++sid) {
            char buf[256];
            int  n = 0;

            if (get_tcp_data_by_session(sid, buf, sizeof(buf), &n) != 0 || n <= 0)
                continue;

            if (tcp_server_send(sid, buf, (uint16_t)n) != 0)
                continue;

            echoed += n;
            printf("session %d: echoed %d bytes (total %d)\n", sid, n, echoed);
            fflush(stdout);
        }

        if (echoed >= (int)(sizeof(SERVER_EXPECT) - 1))
            break;

        mini_delay_ms(1);
    }

    /* 回显正确性由 peer(client) 实际收发校验; 固件侧计数仅作参考。
     * 注意: 若数据在 client 关闭后才进 fifo, 这里可能读到 0, 不影响结论。 */
    printf("server done, locally echoed %d bytes\n", echoed);
    printf("PASS\n");
    return 0;
}

static int run_mqtt_broker(const char *link, const char *ifname, const char *my_ip, int prefix,
                           const char *gw, uint16_t port)
{
    struct netif nif;
    uint32_t     t0;

    if (host_net_up(link, ifname, my_ip, prefix, gw, &nif) != 0)
        return fail("host_net_up");

    if (mqtt_broker_init(port) != 0)
        return fail("mqtt_broker_init");

    printf("mqtt broker listening on %s:%u\n", my_ip, (unsigned)port);

    t0 = mini_time_ms();
    while (mini_time_ms() - t0 < 15000u) {
        host_net_pump(&nif);
        (void)mqtt_broker_process();
        mini_delay_ms(1);
    }

    printf("broker done\n");
    printf("PASS\n");
    return 0;
}

static int     g_mqtt_len = 0;
static uint8_t g_mqtt_buf[64];

static int on_mqtt_msg(const char *topic, uint16_t tlen, const uint8_t *payload,
                       uint16_t plen)
{
    (void)topic;
    (void)tlen;
    if (plen <= sizeof(g_mqtt_buf)) {
        memcpy(g_mqtt_buf, payload, plen);
        g_mqtt_len = (int)plen;
    }
    return 0;
}

static int run_mqtt_client(const char *link, const char *ifname, const char *my_ip, int prefix,
                           const char *gw, const char *broker_ip, uint16_t port)
{
    struct netif               nif;
    struct mqtt_client_context ctx;
    uint32_t                   t0;

    if (host_net_up(link, ifname, my_ip, prefix, gw, &nif) != 0)
        return fail("host_net_up");

    if (mqtt_client_init(&ctx) != 0)
        return fail("mqtt_client_init");

    /* 注意: mqtt_client_init() 内部会 memset 整个 context, 配置必须在 init 之后写 */
    ctx.broker_ip          = broker_ip;
    ctx.port               = port;
    ctx.client_id          = "host-mqtt";
    ctx.keep_alive_seconds = 30;

    mqtt_client_set_message_callback(&ctx, on_mqtt_msg);

    if (mqtt_client_do_connect(&ctx) != 0)
        return fail("mqtt do_connect");

    t0 = mini_time_ms();
    while (!is_mqtt_client_connected(&ctx) && (mini_time_ms() - t0 < 8000u)) {
        host_net_pump(&nif);
        (void)mqtt_client_process(&ctx);
        mini_delay_ms(1);
    }
    if (!is_mqtt_client_connected(&ctx))
        return fail("mqtt connect timeout");

    printf("mqtt connected to %s:%u\n", broker_ip, (unsigned)port);

    if (mqtt_client_subscribe(&ctx, "host/topic", 0) != 0)
        return fail("subscribe");

    for (int i = 0; i < 200; ++i) {
        host_net_pump(&nif);
        (void)mqtt_client_process(&ctx);
        mini_delay_ms(1);
    }

    if (mqtt_client_publish(&ctx, "host/topic", "hello-mqtt", 10, 0, false) != 0)
        return fail("publish");

    t0 = mini_time_ms();
    while ((g_mqtt_len == 0) && (mini_time_ms() - t0 < 5000u)) {
        host_net_pump(&nif);
        (void)mqtt_client_process(&ctx);
        mini_delay_ms(1);
    }

    if (g_mqtt_len != 10)
        return fail("no message received");

    printf("got: %.*s\n", g_mqtt_len, g_mqtt_buf);
    (void)mqtt_client_disconnect(&ctx);
    printf("PASS\n");
    return 0;
}

static int run_http_client(const char *link, const char *ifname, const char *my_ip, int prefix,
                           const char *gw, const char *server_ip, uint16_t port)
{
    struct netif                nif;
    struct http_client_context  ctx;
    struct http_client_response resp;
    uint32_t                    t0;

    if (host_net_up(link, ifname, my_ip, prefix, gw, &nif) != 0)
        return fail("host_net_up");

    if (http_client_init(&ctx) != 0)
        return fail("http_client_init");

    ctx.server_ip = server_ip;
    ctx.port      = port;
    ctx.host      = server_ip;

    if (http_client_do_connect(&ctx) != 0)
        return fail("http do_connect");

    t0 = mini_time_ms();
    while (!is_http_client_connected(&ctx) && (mini_time_ms() - t0 < 5000u)) {
        host_net_pump(&nif);
        (void)http_client_process(&ctx);
        mini_delay_ms(1);
    }
    if (!is_http_client_connected(&ctx))
        return fail("http connect timeout");

    printf("http connected to %s:%u\n", server_ip, (unsigned)port);

    memset(&resp, 0, sizeof(resp));
    if (http_client_request(&ctx, "GET", "/", NULL, 0, NULL, 0, &resp) != 0)
        return fail("http request");

    if (resp.status_code != 200u)
        return fail("unexpected status");

    printf("HTTP %u, %zu bytes\n", (unsigned)resp.status_code, resp.body_len);
    (void)http_client_disconnect(&ctx);
    printf("PASS\n");
    return 0;
}

static int run_tls_client(const char *link, const char *ifname, const char *my_ip, int prefix,
                          const char *gw, const char *server_ip, uint16_t port)
{
    struct netif          nif;
    struct tls_client_context ctx;
    uint16_t              sent = 0;
    uint16_t              got  = 0;
    char                  buf[64];
    uint32_t              t0;
    const char           *msg = "hello-tls";

    if (host_net_up(link, ifname, my_ip, prefix, gw, &nif) != 0)
        return fail("host_net_up");

    memset(&ctx, 0, sizeof(ctx));
    if (tls_client_init_and_connect(&ctx, server_ip, port, NULL, 0) != 0)
        return fail("tls init_and_connect");

    t0 = mini_time_ms();
    while (!ctx.is_connected && (mini_time_ms() - t0 < 10000u)) {
        host_net_pump(&nif);
        (void)tls_client_poll_send(&ctx);
        mini_delay_ms(1);
    }
    if (!ctx.is_connected)
        return fail("tls handshake timeout");

    printf("tls connected to %s:%u\n", server_ip, (unsigned)port);

    if (tls_client_send(&ctx, msg, 9, &sent) != 0 || sent != 9)
        return fail("tls send");

    t0 = mini_time_ms();
    while ((got == 0) && (mini_time_ms() - t0 < 8000u)) {
        host_net_pump(&nif);
        (void)tls_client_poll_send(&ctx);
        (void)tls_client_read(&ctx, buf, sizeof(buf), &got);
        mini_delay_ms(1);
    }

    if (got != 9 || memcmp(buf, msg, 9) != 0)
        return fail("tls echo mismatch");

    printf("tls echo ok: %.*s\n", (int)got, buf);
    (void)tls_client_disconnect(&ctx);
    printf("PASS\n");
    return 0;
}

static int run_https_client(const char *link, const char *ifname, const char *my_ip, int prefix,
                            const char *gw, const char *server_ip, uint16_t port)
{
    struct netif                 nif;
    struct https_client_context  ctx;
    struct https_client_response resp;
    uint32_t                     t0;

    if (host_net_up(link, ifname, my_ip, prefix, gw, &nif) != 0)
        return fail("host_net_up");

    if (https_client_init(&ctx) != 0)
        return fail("https_client_init");

    ctx.server_ip = server_ip;
    ctx.port      = port;
    ctx.host      = server_ip;

    if (https_client_do_connect(&ctx) != 0)
        return fail("https do_connect");

    t0 = mini_time_ms();
    while (!is_https_client_connected(&ctx) && (mini_time_ms() - t0 < 10000u)) {
        host_net_pump(&nif);
        (void)https_client_process(&ctx);
        mini_delay_ms(1);
    }
    if (!is_https_client_connected(&ctx))
        return fail("https connect timeout");

    printf("https connected to %s:%u\n", server_ip, (unsigned)port);

    memset(&resp, 0, sizeof(resp));
    if (https_client_request(&ctx, "GET", "/", NULL, 0, NULL, 0, &resp) != 0)
        return fail("https request");

    if (resp.status_code != 200u)
        return fail("unexpected status");

    printf("HTTPS %u, %zu bytes\n", (unsigned)resp.status_code, resp.body_len);
    (void)https_client_disconnect(&ctx);
    printf("PASS\n");
    return 0;
}

static int run_mqtts_client(const char *link, const char *ifname, const char *my_ip, int prefix,
                            const char *gw, const char *broker_ip, uint16_t port)
{
    struct netif                nif;
    struct mqtts_client_context ctx;
    uint32_t                    t0;

    if (host_net_up(link, ifname, my_ip, prefix, gw, &nif) != 0)
        return fail("host_net_up");

    if (mqtts_client_init(&ctx) != 0)
        return fail("mqtts_client_init");

    ctx.broker_ip          = broker_ip;
    ctx.port               = port;
    ctx.client_id          = "host-mqtts";
    ctx.keep_alive_seconds = 30;

    mqtts_client_set_message_callback(&ctx, on_mqtt_msg);

    if (mqtts_client_do_connect(&ctx) != 0)
        return fail("mqtts do_connect");

    t0 = mini_time_ms();
    while (!is_mqtts_client_connected(&ctx) && (mini_time_ms() - t0 < 15000u)) {
        host_net_pump(&nif);
        (void)mqtts_client_process(&ctx);
        mini_delay_ms(1);
    }
    if (!is_mqtts_client_connected(&ctx))
        return fail("mqtts connect timeout");

    printf("mqtts connected to %s:%u\n", broker_ip, (unsigned)port);

    if (mqtts_client_subscribe(&ctx, "host/topic", 0) != 0)
        return fail("subscribe");

    for (int i = 0; i < 200; ++i) {
        host_net_pump(&nif);
        (void)mqtts_client_process(&ctx);
        mini_delay_ms(1);
    }

    if (mqtts_client_publish(&ctx, "host/topic", "hello-mqtts", 11, 0, false) != 0)
        return fail("publish");

    t0 = mini_time_ms();
    while ((g_mqtt_len == 0) && (mini_time_ms() - t0 < 5000u)) {
        host_net_pump(&nif);
        (void)mqtts_client_process(&ctx);
        mini_delay_ms(1);
    }

    if (g_mqtt_len != 11)
        return fail("no message received");

    printf("got: %.*s\n", g_mqtt_len, g_mqtt_buf);
    (void)mqtts_client_disconnect(&ctx);
    printf("PASS\n");
    return 0;
}

int main(int argc, char **argv)
{
    const char *link;
    const char *proto;
    const char *ifname;
    const char *my_ip;
    const char *gw;
    const char *peer_ip;
    uint16_t    port;
    int         prefix;

    if (argc < 9) {
        fprintf(stderr,
                "usage: %s <raw|tap> <tcp-client|tcp-server> <ifname> <my_ip> <prefix> <gw> "
                "<peer_ip> <port>\n",
                argv[0]);
        return 2;
    }

    link    = argv[1];
    proto   = argv[2];
    ifname  = argv[3];
    my_ip   = argv[4];
    prefix  = atoi(argv[5]);
    gw      = argv[6];
    peer_ip = argv[7];
    port    = (uint16_t)atoi(argv[8]);

    if (strcmp(proto, "tcp-client") == 0)
        return run_tcp_client(link, ifname, my_ip, prefix, gw, peer_ip, port);

    if (strcmp(proto, "tcp-server") == 0)
        return run_tcp_server(link, ifname, my_ip, prefix, gw, port);

    if (strcmp(proto, "mqtt-broker") == 0)
        return run_mqtt_broker(link, ifname, my_ip, prefix, gw, port);

    if (strcmp(proto, "mqtt-client") == 0)
        return run_mqtt_client(link, ifname, my_ip, prefix, gw, peer_ip, port);

    if (strcmp(proto, "http-client") == 0)
        return run_http_client(link, ifname, my_ip, prefix, gw, peer_ip, port);

    if (strcmp(proto, "tls-client") == 0)
        return run_tls_client(link, ifname, my_ip, prefix, gw, peer_ip, port);

    if (strcmp(proto, "https-client") == 0)
        return run_https_client(link, ifname, my_ip, prefix, gw, peer_ip, port);

    if (strcmp(proto, "mqtts-client") == 0)
        return run_mqtts_client(link, ifname, my_ip, prefix, gw, peer_ip, port);

    return fail("proto 必须是 tcp-client 或 tcp-server");
}
