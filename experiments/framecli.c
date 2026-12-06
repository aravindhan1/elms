#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "netutil.h"

#define MAX_FRAME 1024

int main(int argc, char *argv[])
{
    if (argc < 4) {
        fprintf(stderr, "usage: %s <ip> <port> <msg> [msg...]\n", argv[0]);
        return 1;
    }

    int fd = tcp_connect(argv[1], atoi(argv[2]));
    if (fd < 0) {
        perror("connect");
        return 1;
    }

    for (int i = 3; i < argc; i++) {
        size_t len = strlen(argv[i]);
        if (len > MAX_FRAME) {
            fprintf(stderr, "message %d is too long, skipped\n", i - 2);
            continue;
        }

        uint8_t frame[4 + MAX_FRAME];
        uint32_t be = htonl((uint32_t)len);
        memcpy(frame, &be, sizeof(be));
        memcpy(frame + 4, argv[i], len);

        if (send_all(fd, frame, 4 + len) != 0) {    /* one send per frame */
            perror("send");
            break;
        }
    }

    close(fd);
    return 0;
}
