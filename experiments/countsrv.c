#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include "netutil.h"

int main(int argc, char *argv[])
{
    int port = (argc > 1) ? atoi(argv[1]) : 5555;

    int lfd = tcp_listen(port);
    if (lfd < 0) {
        perror("tcp_listen");
        return 1;
    }
    printf("waiting on port %d\n", port);

    int cfd = accept(lfd, NULL, NULL);
    if (cfd < 0) {
        perror("accept");
        return 1;
    }

    sleep(1);                       /* let the client finish sending first */

    char buf[4096];
    ssize_t n;
    int calls = 0;
    long total = 0;

    while ((n = recv(cfd, buf, sizeof(buf), 0)) > 0) {
        calls++;
        total += n;
        if (calls <= 6)
            printf("recv #%d returned %zd bytes\n", calls, n);
    }
    printf("total %ld bytes in %d recv calls\n", total, calls);

    close(cfd);
    close(lfd);
    return 0;
}
