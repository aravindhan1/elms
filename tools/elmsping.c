#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include "elms_conn.h"

static long long now_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}

int main(int argc, char *argv[])
{
    if (argc < 3) {
        fprintf(stderr, "usage: %s <ip> <port> [count]\n", argv[0]);
        return 1;
    }
    int count = (argc > 3) ? atoi(argv[3]) : 5;

    int fd = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port = htons((uint16_t)atoi(argv[2]));
    if (fd < 0 || inet_pton(AF_INET, argv[1], &a.sin_addr) != 1 ||
        connect(fd, (struct sockaddr *)&a, sizeof(a)) != 0) {
        perror("connect");
        return 1;
    }

    struct timeval tv = { .tv_sec = 0, .tv_usec = 200000 };     /* 200 ms per recv */
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    elms_conn_t c;
    if (elms_conn_init(&c, fd, 4096, 4096) != 0) {
        fprintf(stderr, "out of memory\n");
        return 1;
    }

    double sum = 0, min = 1e9, max = 0;
    int ok = 0;

    for (int i = 1; i <= count; i++) {
        long long t0 = now_us();
        if (elms_conn_send(&c, ELMS_MSG_PING, 0, (uint32_t)i, "ping", 4) != ELMS_CONN_OK ||
            elms_conn_flush(&c, NULL) != ELMS_CONN_OK) {
            printf("send failed\n");
            break;
        }

        int got = 0;
        while (!got && now_us() - t0 < 2000000) {
            int r = elms_conn_fill(&c);
            if (r != ELMS_CONN_OK) {
                printf("connection closed by the server\n");
                goto done;
            }
            elms_msg_t m;
            int d = elms_conn_next(&c, &m);
            if (d < 0) {
                printf("protocol error: %s\n", elms_proto_strerror(d));
                goto done;
            }
            if (d == ELMS_PROTO_OK && m.type == ELMS_MSG_PONG && m.request_id == (uint32_t)i)
                got = 1;
        }

        if (got) {
            double ms = (double)(now_us() - t0) / 1000.0;
            printf("seq %d: %.2f ms\n", i, ms);
            sum += ms;
            if (ms < min) min = ms;
            if (ms > max) max = ms;
            ok++;
        } else {
            printf("seq %d: timeout\n", i);
        }
        usleep(200000);
    }

done:
    if (ok > 0)
        printf("%d/%d replies, min %.2f / avg %.2f / max %.2f ms\n",
               ok, count, min, sum / ok, max);
    elms_conn_close(&c);
    return 0;
}
