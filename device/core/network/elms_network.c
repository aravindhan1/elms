#include "elms_network.h"

#include <arpa/inet.h>
#include <errno.h>
#include <ifaddrs.h>
#include <linux/netlink.h>
#include <linux/rtnetlink.h>
#include <net/if.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

/* ---------- helpers for /sys/class/net (same idea as Step 2.2) ---------- */

static int read_sys_str(const char *ifname, const char *file,
                        char *buf, size_t len)
{
    char path[256];
    snprintf(path, sizeof(path), "/sys/class/net/%s/%s", ifname, file);

    FILE *fp = fopen(path, "r");
    if (fp == NULL)
        return -1;

    if (fgets(buf, (int)len, fp) == NULL) {
        fclose(fp);
        return -1;
    }
    fclose(fp);

    buf[strcspn(buf, "\n")] = '\0';
    return 0;
}

static int read_sys_u64(const char *ifname, const char *file, uint64_t *out)
{
    char path[256];
    snprintf(path, sizeof(path), "/sys/class/net/%s/%s", ifname, file);

    FILE *fp = fopen(path, "r");
    if (fp == NULL)
        return -1;

    unsigned long long v;
    int n = fscanf(fp, "%llu", &v);
    fclose(fp);
    if (n != 1)
        return -1;

    *out = v;
    return 0;
}

/* ---------- interface list (Step 2.3 turned into a function) ---------- */

int elms_net_list(elms_net_iface_t *out, size_t max, size_t *count)
{
    if (out == NULL || count == NULL || max == 0)
        return -1;

    struct ifaddrs *list, *ifa;
    if (getifaddrs(&list) != 0)
        return -1;

    size_t n = 0;

    /* Pass 1: one record per interface, from the AF_PACKET entries. */
    for (ifa = list; ifa != NULL && n < max; ifa = ifa->ifa_next) {
        if (ifa->ifa_addr == NULL || ifa->ifa_addr->sa_family != AF_PACKET)
            continue;

        elms_net_iface_t *it = &out[n];
        memset(it, 0, sizeof(*it));

        snprintf(it->name, sizeof(it->name), "%s", ifa->ifa_name);
        it->is_up      = (ifa->ifa_flags & IFF_UP) != 0;
        it->is_running = (ifa->ifa_flags & IFF_RUNNING) != 0;

        if (read_sys_str(it->name, "address", it->mac, sizeof(it->mac)) != 0)
            it->mac[0] = '\0';
        if (read_sys_u64(it->name, "statistics/rx_bytes", &it->rx_bytes) != 0)
            it->rx_bytes = 0;
        if (read_sys_u64(it->name, "statistics/tx_bytes", &it->tx_bytes) != 0)
            it->tx_bytes = 0;

        n++;
    }

    /* Pass 2: attach the IPv4 address to the matching record. */
    for (ifa = list; ifa != NULL; ifa = ifa->ifa_next) {
        if (ifa->ifa_addr == NULL || ifa->ifa_addr->sa_family != AF_INET)
            continue;

        for (size_t i = 0; i < n; i++) {
            if (strcmp(out[i].name, ifa->ifa_name) != 0)
                continue;
            if (out[i].ipv4[0] != '\0')
                break;                      /* keep the first address only */

            struct sockaddr_in *sin = (struct sockaddr_in *)ifa->ifa_addr;
            inet_ntop(AF_INET, &sin->sin_addr, out[i].ipv4,
                      sizeof(out[i].ipv4));
            break;
        }
    }

    freeifaddrs(list);
    *count = n;
    return 0;
}

/* ---------- Netlink events (Step 2.4 turned into functions) ---------- */

int elms_net_event_open(void)
{
    int fd = socket(AF_NETLINK, SOCK_RAW | SOCK_NONBLOCK | SOCK_CLOEXEC,
                    NETLINK_ROUTE);
    if (fd < 0)
        return -1;

    struct sockaddr_nl addr;
    memset(&addr, 0, sizeof(addr));
    addr.nl_family = AF_NETLINK;
    addr.nl_groups = RTMGRP_LINK | RTMGRP_IPV4_IFADDR;

    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static void fill_name(unsigned int index, char *name, size_t len)
{
    char tmp[IF_NAMESIZE];

    if (if_indextoname(index, tmp) != NULL)
        snprintf(name, len, "%s", tmp);
    else
        snprintf(name, len, "index-%u", index);
}

int elms_net_event_read(int fd, elms_net_event_t *out, size_t max,
                        size_t *count)
{
    if (out == NULL || count == NULL || max == 0)
        return -1;
    *count = 0;

    _Alignas(struct nlmsghdr) char buf[8192];
    ssize_t r = recv(fd, buf, sizeof(buf), 0);
    if (r < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
            return 0;                       /* nothing to read right now */
        return -1;                          /* includes ENOBUFS (events lost) */
    }
    if (r == 0)
        return -1;

    unsigned int len = (unsigned int)r;     /* unsigned: matches nlmsg_len */
    size_t n = 0;
    struct nlmsghdr *nh = (struct nlmsghdr *)buf;

    for (; NLMSG_OK(nh, len) && n < max; nh = NLMSG_NEXT(nh, len)) {
        elms_net_event_t *ev = &out[n];

        if (nh->nlmsg_type == RTM_NEWLINK || nh->nlmsg_type == RTM_DELLINK) {
            struct ifinfomsg *ifi = NLMSG_DATA(nh);

            memset(ev, 0, sizeof(*ev));
            ev->type = (nh->nlmsg_type == RTM_DELLINK)
                           ? ELMS_NET_LINK_REMOVED : ELMS_NET_LINK_CHANGED;
            fill_name((unsigned int)ifi->ifi_index, ev->name, sizeof(ev->name));
            ev->is_up      = (ifi->ifi_flags & IFF_UP) != 0;
            ev->is_running = (ifi->ifi_flags & IFF_RUNNING) != 0;
            n++;

        } else if (nh->nlmsg_type == RTM_NEWADDR ||
                   nh->nlmsg_type == RTM_DELADDR) {
            struct ifaddrmsg *ifa = NLMSG_DATA(nh);

            if (ifa->ifa_family != AF_INET)
                continue;                   /* ignore IPv6 for now */

            memset(ev, 0, sizeof(*ev));
            ev->type = (nh->nlmsg_type == RTM_DELADDR)
                           ? ELMS_NET_ADDR_REMOVED : ELMS_NET_ADDR_ADDED;
            fill_name(ifa->ifa_index, ev->name, sizeof(ev->name));

            /* The IP itself is in an attribute after the fixed header. */
            struct rtattr *rta = IFA_RTA(ifa);
            int rlen = (int)IFA_PAYLOAD(nh);
            for (; RTA_OK(rta, rlen); rta = RTA_NEXT(rta, rlen)) {
                if (rta->rta_type == IFA_LOCAL) {
                    inet_ntop(AF_INET, RTA_DATA(rta), ev->ipv4,
                              sizeof(ev->ipv4));
                    break;
                }
            }
            n++;
        }
    }

    *count = n;
    return 0;
}