#include "elms_notify.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <stddef.h>
#include <unistd.h>

int elms_notify(const char *state)
{
    if (state == NULL || state[0] == '\0')
        return -1;

    const char *sock = getenv("NOTIFY_SOCKET");
    if (sock == NULL || sock[0] == '\0')
        return 0;

    if (sock[0] != '/' && sock[0] != '@')
        return -1;

    size_t slen = strlen(sock);
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;

    socklen_t addrlen;
    if (sock[0] == '@') {
        if (slen > sizeof(addr.sun_path))
            return -1;
        addr.sun_path[0] = '\0';
        memcpy(addr.sun_path + 1, sock + 1, slen - 1);
        addrlen = (socklen_t)(offsetof(struct sockaddr_un, sun_path) + slen);
    } else {
        if (slen >= sizeof(addr.sun_path))
            return -1;
        memcpy(addr.sun_path, sock, slen + 1);
        addrlen = (socklen_t)(offsetof(struct sockaddr_un, sun_path) + slen + 1);
    }

    int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return -1;

    ssize_t w = sendto(fd, state, strlen(state), MSG_NOSIGNAL,
                       (struct sockaddr *)&addr, addrlen);
    int saved = errno;
    close(fd);
    errno = saved;
    return (w == (ssize_t)strlen(state)) ? 0 : -1;
}

int elms_watchdog_interval_ms(void)
{
    const char *usec_s = getenv("WATCHDOG_USEC");
    if (usec_s == NULL || usec_s[0] == '\0')
        return 0;

    const char *pid_s = getenv("WATCHDOG_PID");
    if (pid_s != NULL && pid_s[0] != '\0') {
        char *ep = NULL;
        long p = strtol(pid_s, &ep, 10);
        if (ep == pid_s || *ep != '\0' || p <= 0 || (pid_t)p != getpid())
            return 0;
    }

    char *end = NULL;
    long long usec = strtoll(usec_s, &end, 10);
    if (end == usec_s || *end != '\0' || usec <= 0)
        return 0;

    long long half_ms = usec / 2000LL;
    if (half_ms < 1)
        half_ms = 1;
    if (half_ms > 600000LL)
        half_ms = 600000LL;
    return (int)half_ms;
}
