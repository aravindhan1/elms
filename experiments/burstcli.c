#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "netutil.h"

int main(int argc, char *argv[])
{
    if (argc < 3) {
        fprintf(stderr, "usage: %s <ip> <port> [big]\n", argv[0]);
        return 1;
    }

    int fd = tcp_connect(argv[1], atoi(argv[2]));
    if (fd < 0) {
        perror("connect");
        return 1;
    }

    send_all(fd, "AAAA\n", 5);
    send_all(fd, "BBBBBB\n", 7);
    send_all(fd, "CC\n", 3);

    if (argc > 3 && strcmp(argv[3], "big") == 0) {
        static char big[200000];
        memset(big, 'x', sizeof(big));
        send_all(fd, big, sizeof(big));
    }

    close(fd);
    return 0;
}
