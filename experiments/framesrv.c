#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "netutil.h"

#define MAX_FRAME 1024

int main(int argc, char *argv[])
{
    int port = (argc > 1) ? atoi(argv[1]) : 5555;

    int lfd = tcp_listen(port);
    if (lfd < 0) {
        perror("tcp_listen");
        return 1;
    }
    printf("frame server on port %d (max frame %d)\n", port, MAX_FRAME);

    for (;;) {
        int cfd = accept(lfd, NULL, NULL);
        if (cfd < 0) {
            if (errno == EINTR)
                continue;
            perror("accept");
            break;
        }
        printf("client connected\n");

        for (;;) {
            uint8_t hdr[4];
            int r = recv_all(cfd, hdr, sizeof(hdr));
            if (r == 1) {
                printf("client closed the connection\n");
                break;
            }
            if (r < 0) {
                printf("error or truncated header: closing\n");
                break;
            }

            uint32_t len;
            memcpy(&len, hdr, sizeof(len));     /* memcpy: no alignment tricks */
            len = ntohl(len);                   /* network order -> host order */

            if (len > MAX_FRAME) {              /* NEVER trust the sender */
                printf("bad frame length %u: closing\n", (unsigned)len);
                break;
            }

            char payload[MAX_FRAME + 1];
            if (len > 0 && recv_all(cfd, payload, len) != 0) {
                printf("truncated frame: closing\n");
                break;
            }
            payload[len] = '\0';

            printf("frame (%u bytes): %s\n", (unsigned)len, payload);
        }
        close(cfd);
    }

    close(lfd);
    return 0;
}
