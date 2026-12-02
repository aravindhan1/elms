#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <unistd.h>

#include "elms_network.h"

static void print_event(const elms_net_event_t *e)
{
    switch (e->type) {
    case ELMS_NET_LINK_CHANGED:
        printf("[link ] %-12s %s %s\n", e->name,
               e->is_up ? "UP" : "DOWN",
               e->is_running ? "RUNNING" : "NO-LINK");
        break;
    case ELMS_NET_LINK_REMOVED:
        printf("[link ] %-12s REMOVED\n", e->name);
        break;
    case ELMS_NET_ADDR_ADDED:
        printf("[addr ] %-12s + %s\n", e->name, e->ipv4);
        break;
    case ELMS_NET_ADDR_REMOVED:
        printf("[addr ] %-12s - %s\n", e->name, e->ipv4);
        break;
    }
    fflush(stdout);
}

int main(void)
{
    elms_net_iface_t ifs[32];
    size_t n = 0;

    if (elms_net_list(ifs, 32, &n) != 0) {
        fprintf(stderr, "elms_net_list failed\n");
        return 1;
    }

    printf("%-12s %-17s %-16s %-4s %-8s %10s %10s\n",
           "NAME", "MAC", "IPV4", "UP", "LINK", "RX(KB)", "TX(KB)");
    for (size_t i = 0; i < n; i++) {
        printf("%-12s %-17s %-16s %-4s %-8s %10.1f %10.1f\n",
               ifs[i].name, ifs[i].mac, ifs[i].ipv4,
               ifs[i].is_up ? "yes" : "no",
               ifs[i].is_running ? "running" : "no-link",
               (double)ifs[i].rx_bytes / 1024.0,
               (double)ifs[i].tx_bytes / 1024.0);
    }

    int fd = elms_net_event_open();
    if (fd < 0) {
        perror("elms_net_event_open");
        return 1;
    }

    printf("\nWatching for events (Ctrl+C to quit)...\n");

    struct pollfd pfd = { .fd = fd, .events = POLLIN };

    for (;;) {
        int r = poll(&pfd, 1, -1);          /* sleep until the fd is readable */
        if (r < 0) {
            if (errno == EINTR)
                continue;
            perror("poll");
            break;
        }

        if (pfd.revents & POLLIN) {
            elms_net_event_t evs[64];
            size_t cnt = 0;

            if (elms_net_event_read(fd, evs, 64, &cnt) != 0) {
                fprintf(stderr, "event read failed\n");
                break;
            }
            for (size_t i = 0; i < cnt; i++)
                print_event(&evs[i]);
        }
    }

    close(fd);
    return 0;
}