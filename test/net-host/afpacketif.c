/**
 * @file afpacketif.c
 * @brief AF_PACKET <-> lwIP netif 适配层
 * @note  发送走 netif->linkoutput (完整以太网帧), 接收用非阻塞 recv 后
 *        交给 netif->input (ethernet_input), ARP 由 lwIP 的 etharp 处理。
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "afpacketif.h"

#include <errno.h>
#include <net/ethernet.h>
#include <net/if.h>
#include <stdio.h>
#include <string.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

#include <linux/if_packet.h>
#include <linux/if_tun.h>

#include "lwip/etharp.h"
#include "lwip/pbuf.h"

/* 发送一个完整以太网帧 (p 已含 14 字节头)
 * 注意: 必须用 send() 而不是 sendmsg()+手填 sockaddr_ll —— socket 已经 bind 到
 * 具体接口, Linux 对 sendmsg 的 sll 字段要求更严, 字段不全时帧会被静默丢弃
 * (实测: 返回成功但 tcpdump 看不到)。send() 与 Python raw socket 的行为一致。 */
static err_t afp_linkoutput(struct netif *netif, struct pbuf *p)
{
    struct afp_state *st = (struct afp_state *)netif->state;
    uint8_t           frame[1600];

    if ((st == NULL) || (st->fd < 0))
        return ERR_IF;
    if (p->tot_len > sizeof(frame))
        return ERR_BUF;

    (void)pbuf_copy_partial(p, frame, p->tot_len, 0);

    /* write 对 AF_PACKET socket 与 TAP 字符设备都有效 (send 在 TUN 上会 ENOTSOCK) */
    if (write(st->fd, frame, p->tot_len) != (ssize_t)p->tot_len)
        return ERR_IF;

    return ERR_OK;
}

err_t afp_link_init(struct netif *netif)
{
    struct afp_state *st = (struct afp_state *)netif->state;

    if (st == NULL)
        return ERR_ARG;

    netif->name[0] = 'a';
    netif->name[1] = 'f';
    netif->mtu     = 1500;
    netif->hwaddr_len = 6;
    memcpy(netif->hwaddr, st->mac, 6);

    /* output 交给 etharp (查 ARP 并加头), 真正发帧走 linkoutput */
    netif->output     = etharp_output;
    netif->linkoutput = afp_linkoutput;
    netif->flags      = NETIF_FLAG_BROADCAST | NETIF_FLAG_ETHARP | NETIF_FLAG_ETHERNET |
                   NETIF_FLAG_LINK_UP;
    return ERR_OK;
}

int afp_open(const char *ifname, struct afp_state *st)
{
    struct sockaddr_ll sll;
    struct ifreq       ifr;
    int                fd;

    if ((ifname == NULL) || (st == NULL))
        return -1;

    fd = socket(AF_PACKET, SOCK_RAW, htons(ETH_P_ALL));
    if (fd < 0)
        return -1;

    memset(&sll, 0, sizeof(sll));
    sll.sll_family   = AF_PACKET;
    sll.sll_protocol = htons(ETH_P_ALL);
    sll.sll_ifindex  = (int)if_nametoindex(ifname);

    if (sll.sll_ifindex == 0) {
        close(fd);
        errno = ENODEV;
        return -1;
    }

    if (bind(fd, (struct sockaddr *)&sll, sizeof(sll)) < 0) {
        close(fd);
        return -1;
    }

    memset(&ifr, 0, sizeof(ifr));
    (void)snprintf(ifr.ifr_name, sizeof(ifr.ifr_name), "%s", ifname);
    if (ioctl(fd, SIOCGIFHWADDR, &ifr) < 0) {
        close(fd);
        return -1;
    }

    st->fd      = fd;
    st->ifindex = sll.sll_ifindex;
    memcpy(st->mac, ifr.ifr_hwaddr.sa_data, 6);
    return 0;
}

int tap_open(const char *ifname, struct afp_state *st)
{
    struct ifreq ifr;
    int          fd;
    int          s;

    if ((ifname == NULL) || (st == NULL))
        return -1;

    fd = open("/dev/net/tun", O_RDWR);
    if (fd < 0)
        return -1;

    memset(&ifr, 0, sizeof(ifr));
    ifr.ifr_flags = IFF_TAP | IFF_NO_PI; /* 无 4 字节 PI 头, 纯以太网帧 */
    (void)snprintf(ifr.ifr_name, IFNAMSIZ, "%s", ifname);

    if (ioctl(fd, TUNSETIFF, &ifr) < 0) {
        close(fd);
        return -1;
    }

    /* MAC 由内核给 TAP 分配, 通过 AF_INET socket 查 */
    s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s < 0) {
        close(fd);
        return -1;
    }

    memset(&ifr, 0, sizeof(ifr));
    (void)snprintf(ifr.ifr_name, IFNAMSIZ, "%s", ifname);
    if (ioctl(s, SIOCGIFHWADDR, &ifr) < 0) {
        close(s);
        close(fd);
        return -1;
    }
    close(s);

    st->fd      = fd;
    st->ifindex = (int)if_nametoindex(ifname);
    memcpy(st->mac, ifr.ifr_hwaddr.sa_data, 6);
    return 0;
}

int afp_poll(struct netif *netif)
{
    struct afp_state *st = (struct afp_state *)netif->state;
    uint8_t           buf[2048];
    int               handled = 0;

    if ((st == NULL) || (st->fd < 0))
        return 0;

    for (;;) {
        struct pollfd pfd;

        pfd.fd     = st->fd;
        pfd.events = POLLIN;

        if (poll(&pfd, 1, 0) <= 0)
            break;

        ssize_t len = read(st->fd, buf, sizeof(buf));

        if (len <= 0)
            break;
        if (len < (ssize_t)sizeof(struct eth_hdr))
            continue;

        struct pbuf *p = pbuf_alloc(PBUF_RAW, (u16_t)len, PBUF_POOL);

        if (p == NULL)
            continue;

        if (pbuf_take(p, buf, (u16_t)len) != ERR_OK) {
            pbuf_free(p);
            continue;
        }

        /* ethernet_input 会按目的 MAC / 类型过滤, 非本机的帧直接丢弃 */
        if (netif->input(p, netif) != ERR_OK)
            pbuf_free(p);
        handled++;
    }

    return handled;
}
