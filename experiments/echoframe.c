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
            fprintf(stderr, "message %d too long, skipped\n", i - 2);
            continue;
        }

        uint8_t frame[4 + MAX_FRAME];
        uint32_t be = htonl((uint32_t)len);
        memcpy(frame, &be, 4);
        memcpy(frame + 4, argv[i], len);
        if (send_all(fd, frame, 4 + len) != 0) {
            perror("send");
            break;
        }

        uint8_t hdr[4];
        if (recv_all(fd, hdr, 4) != 0) {
            fprintf(stderr, "no reply\n");
            break;
        }
        uint32_t rlen;
        memcpy(&rlen, hdr, 4);
        rlen = ntohl(rlen);
        if (rlen > MAX_FRAME) {
            fprintf(stderr, "bad reply length %u\n", (unsigned)rlen);
            break;
        }

        char reply[MAX_FRAME + 1];
        if (rlen > 0 && recv_all(fd, reply, rlen) != 0) {
            fprintf(stderr, "truncated reply\n");
            break;
        }
        reply[rlen] = '\0';
        printf("reply: %s\n", reply);
    }

    close(fd);
    return 0;
}
