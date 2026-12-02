#include <stdio.h>
#include <string.h>
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <sys/socket.h>

/* Read a short text value such as MAC address from /sys/class/net/<ifname>/<file>. */
static int read_net_str(const char *ifname, const char *file,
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

    buf[strcspn(buf, "\n")] = '\0';   /* remove the trailing newline */
    return 0;
}

int main(void)
{
    struct ifaddrs *list, *ifa;

    if (getifaddrs(&list) != 0) {
        perror("getifaddrs");
        return 1;
    }

    for (ifa = list; ifa != NULL; ifa = ifa->ifa_next) {
        if (ifa->ifa_addr == NULL)
            continue;

        if (ifa->ifa_addr->sa_family != AF_INET)
            continue;                      /* skip everything that is not IPv4 */

        struct sockaddr_in *sin = (struct sockaddr_in *)ifa->ifa_addr;
        char ip[INET_ADDRSTRLEN];
        inet_ntop(AF_INET, &sin->sin_addr, ip, sizeof(ip));

        char mac[32];
        if (read_net_str(ifa->ifa_name, "address", mac, sizeof(mac)) != 0)
            snprintf(mac, sizeof(mac), "n/a");

        printf("%-10s %-16s %-18s %s  %s\n",
               ifa->ifa_name, ip, mac,
               (ifa->ifa_flags & IFF_UP)      ? "UP"      : "DOWN",
               (ifa->ifa_flags & IFF_RUNNING) ? "RUNNING" : "NO-LINK");
    }

    freeifaddrs(list);
    return 0;
}