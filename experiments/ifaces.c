#include <stdio.h>
#include <ifaddrs.h>

int main(void)
{
    struct ifaddrs *list, *ifa;

    if (getifaddrs(&list) != 0) {
        perror("getifaddrs");
        return 1;
    }

    for (ifa = list; ifa != NULL; ifa = ifa->ifa_next)
        printf("%s\n", ifa->ifa_name);

    freeifaddrs(list);
    return 0;
}