#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <sys/socket.h>
#include <linux/netlink.h>
#include <linux/rtnetlink.h>
#include <net/if.h>

int main(void)
{
    int fd = socket(AF_NETLINK, SOCK_RAW, NETLINK_ROUTE);
    if (fd < 0) {
        perror("socket");
        return 1;
    }

    struct sockaddr_nl addr;
    memset(&addr, 0, sizeof(addr));
    addr.nl_family = AF_NETLINK;
    addr.nl_groups = RTMGRP_LINK;          /* subscribe to link events */

    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        perror("bind");
        close(fd);
        return 1;
    }

    printf("Waiting for link events (Ctrl+C to quit)...\n");

    char buf[8192];
    for (;;) {
        ssize_t n = recv(fd, buf, sizeof(buf), 0);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            perror("recv");
            break;
        }

        int len = (int)n;
        struct nlmsghdr *nh = (struct nlmsghdr *)buf;

        for (; NLMSG_OK(nh, len); nh = NLMSG_NEXT(nh, len)) {
            if (nh->nlmsg_type != RTM_NEWLINK && nh->nlmsg_type != RTM_DELLINK)
                continue;

            struct ifinfomsg *ifi = NLMSG_DATA(nh);

            char name[IF_NAMESIZE];
            if (if_indextoname((unsigned int)ifi->ifi_index, name) == NULL)
                snprintf(name, sizeof(name), "index-%d", ifi->ifi_index);

            printf("%-8s %-12s %-5s %s\n",
                   (nh->nlmsg_type == RTM_NEWLINK) ? "NEWLINK" : "DELLINK",
                   name,
                   (ifi->ifi_flags & IFF_UP)      ? "UP"      : "DOWN",
                   (ifi->ifi_flags & IFF_RUNNING) ? "RUNNING" : "NO-LINK");
        }
    }

    close(fd);
    return 0;
}