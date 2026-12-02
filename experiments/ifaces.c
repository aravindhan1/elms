#include <stdio.h>
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <sys/socket.h>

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

        printf("%-10s %-16s %s  %s\n",
               ifa->ifa_name, ip,
               (ifa->ifa_flags & IFF_UP)      ? "UP"      : "DOWN",
               (ifa->ifa_flags & IFF_RUNNING) ? "RUNNING" : "NO-LINK");
    }

    freeifaddrs(list);
    return 0;
}