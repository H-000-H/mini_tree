/**
 * @file host_net.c
 * @brief lwIP + 网卡初始化 (AF_PACKET / TAP)
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "host_net.h"

#include <stdio.h>
#include <string.h>

#include "lwip/init.h"
#include "lwip/ip_addr.h"
#include "lwip/timeouts.h"
#include "netif/ethernet.h"

#include "afpacketif.h"

static struct afp_state g_afp;
static struct netif    *g_nif;

int host_net_up(const char *link_mode, const char *ifname, const char *ip_s, int prefix,
                const char *gw_s, struct netif *nif)
{
    ip4_addr_t ip;
    ip4_addr_t mask;
    ip4_addr_t gw;

    if ((link_mode == NULL) || (ifname == NULL) || (ip_s == NULL) || (gw_s == NULL) ||
        (nif == NULL))
        return -1;

    if ((prefix < 1) || (prefix > 30))
        return -1;

    if ((ip4addr_aton(ip_s, &ip) == 0) || (ip4addr_aton(gw_s, &gw) == 0))
        return -1;

    uint32_t m = 0xFFFFFFFFu << (32 - prefix);
    IP4_ADDR(&mask, (m >> 24) & 0xFF, (m >> 16) & 0xFF, (m >> 8) & 0xFF, m & 0xFF);

    lwip_init();

    if (strcmp(link_mode, "raw") == 0) {
        if (afp_open(ifname, &g_afp) < 0) {
            perror("afp_open (需要 root / CAP_NET_RAW)");
            return -1;
        }
    } else if (strcmp(link_mode, "tap") == 0) {
        if (tap_open(ifname, &g_afp) < 0) {
            perror("tap_open (需要 root, 且设备已 ip tuntap add)");
            return -1;
        }
    } else {
        fprintf(stderr, "link_mode 必须是 raw 或 tap\n");
        return -1;
    }

    printf("iface=%s mac=%02x:%02x:%02x:%02x:%02x:%02x\n", ifname, g_afp.mac[0], g_afp.mac[1],
           g_afp.mac[2], g_afp.mac[3], g_afp.mac[4], g_afp.mac[5]);

    if (netif_add(nif, &ip, &mask, &gw, &g_afp, afp_link_init, ethernet_input) == NULL)
        return -1;

    netif_set_up(nif);
    netif_set_link_up(nif);
    g_nif = nif;

    {
        char ip_buf[16];
        char gw_buf[16];

        (void)snprintf(ip_buf, sizeof(ip_buf), "%s", ip4addr_ntoa(&ip));
        (void)snprintf(gw_buf, sizeof(gw_buf), "%s", ip4addr_ntoa(&gw));
        printf("lwip ip=%s/%d gw=%s\n", ip_buf, prefix, gw_buf);
    }

    return 0;
}

void host_net_pump(struct netif *nif)
{
    sys_check_timeouts();
    (void)afp_poll(nif);
}

/* 供 transport_glue 的等待循环调用, 让阻塞式握手也能收到包 */
void network_transport_idle(void)
{
    if (g_nif != NULL)
        host_net_pump(g_nif);
}
