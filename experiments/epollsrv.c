#define _GNU_SOURCE

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/signalfd.h>

#include "netutil.h"

#define MAX_FRAME   1024
#define MAX_CLIENTS 64
#define IN_CAP      (4 + MAX_FRAME)
#define OUT_CAP     (8 * (4 + MAX_FRAME))

typedef enum { K_FREE = 0, K_LISTEN, K_SIGNAL, K_CLIENT } kind_t;

typedef struct {
    kind_t  kind;
    int     fd;
    int     in_use;
    uint8_t in[IN_CAP];
    size_t  in_len;
    uint8_t out[OUT_CAP];
    size_t  out_off;            /* first unsent byte */
    size_t  out_len;            /* end of queued data */
    int     want_out;           /* currently subscribed to EPOLLOUT? */
} conn_t;

static conn_t g_clients[MAX_CLIENTS];
static int g_epfd = -1;

static int set_nonblock(int fd)
{
    int fl = fcntl(fd, F_GETFL, 0);
    if (fl < 0)
        return -1;
    return fcntl(fd, F_SETFL, fl | O_NONBLOCK);
}

static int ep_add(int fd, uint32_t events, void *ptr)
{
    struct epoll_event ev;
    memset(&ev, 0, sizeof(ev));
    ev.events = events;
    ev.data.ptr = ptr;
    return epoll_ctl(g_epfd, EPOLL_CTL_ADD, fd, &ev);
}

static int ep_mod(conn_t *c, uint32_t events)
{
    struct epoll_event ev;
    memset(&ev, 0, sizeof(ev));
    ev.events = events;
    ev.data.ptr = c;
    return epoll_ctl(g_epfd, EPOLL_CTL_MOD, c->fd, &ev);
}

static void close_client(conn_t *c)
{
    printf("client fd %d closed\n", c->fd);
    epoll_ctl(g_epfd, EPOLL_CTL_DEL, c->fd, NULL);
    close(c->fd);
    memset(c, 0, sizeof(*c));           /* in_use becomes 0 */
}

/* Queue one frame for sending. Returns -1 if the client is too slow. */
static int queue_frame(conn_t *c, const void *payload, uint32_t len)
{
    size_t pending = c->out_len - c->out_off;

    if (pending + 4 + len > OUT_CAP)
        return -1;

    if (c->out_off > 0) {               /* move unsent data to the front */
        memmove(c->out, c->out + c->out_off, pending);
        c->out_off = 0;
        c->out_len = pending;
    }

    uint32_t be = htonl(len);
    memcpy(c->out + c->out_len, &be, 4);
    memcpy(c->out + c->out_len + 4, payload, len);
    c->out_len += 4 + len;
    return 0;
}

/* Send what the socket accepts. Subscribe to EPOLLOUT only while data
 * remains, otherwise epoll would wake us constantly. */
static int flush_out(conn_t *c)
{
    while (c->out_off < c->out_len) {
        ssize_t w = send(c->fd, c->out + c->out_off,
                         c->out_len - c->out_off, MSG_NOSIGNAL);
        if (w < 0) {
            if (errno == EINTR)
                continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK)
                break;                  /* socket full: wait for EPOLLOUT */
            return -1;
        }
        c->out_off += (size_t)w;
    }

    int pending = (c->out_off < c->out_len);
    if (!pending)
        c->out_off = c->out_len = 0;

    if (pending != c->want_out) {
        c->want_out = pending;
        if (ep_mod(c, EPOLLIN | (pending ? EPOLLOUT : 0)) != 0)
            return -1;
    }
    return 0;
}

/* Returns 0 to keep the client, -1 to close it. */
static int on_readable(conn_t *c)
{
    ssize_t n = recv(c->fd, c->in + c->in_len, sizeof(c->in) - c->in_len, 0);
    if (n < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
            return 0;
        return -1;
    }
    if (n == 0)
        return -1;                      /* peer closed */
    c->in_len += (size_t)n;

    for (;;) {
        if (c->in_len < 4)
            break;                      /* header not complete yet */

        uint32_t len;
        memcpy(&len, c->in, 4);
        len = ntohl(len);

        if (len > MAX_FRAME) {          /* validate BEFORE using len */
            printf("fd %d: bad frame length %u\n", c->fd, (unsigned)len);
            return -1;
        }

        size_t total = 4 + (size_t)len;
        if (c->in_len < total)
            break;                      /* frame not complete yet */

        printf("fd %d: frame (%u bytes): %.*s\n",
               c->fd, (unsigned)len, (int)len, (char *)(c->in + 4));

        if (queue_frame(c, c->in + 4, len) != 0) {
            printf("fd %d: too slow, dropping\n", c->fd);
            return -1;
        }

        memmove(c->in, c->in + total, c->in_len - total);
        c->in_len -= total;
    }

    return flush_out(c);
}

static void on_accept(int lfd)
{
    for (;;) {
        struct sockaddr_in peer;
        socklen_t plen = sizeof(peer);

        int fd = accept4(lfd, (struct sockaddr *)&peer, &plen,
                         SOCK_NONBLOCK | SOCK_CLOEXEC);
        if (fd < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK)
                return;                 /* no more waiting connections */
            if (errno == EINTR)
                continue;
            perror("accept4");
            return;
        }

        conn_t *c = NULL;
        for (int i = 0; i < MAX_CLIENTS; i++) {
            if (!g_clients[i].in_use) {
                c = &g_clients[i];
                break;
            }
        }
        if (c == NULL) {
            printf("too many clients, rejecting\n");
            close(fd);
            continue;
        }

        c->kind = K_CLIENT;
        c->fd = fd;
        c->in_use = 1;

        if (ep_add(fd, EPOLLIN, c) != 0) {
            perror("epoll_ctl add");
            close(fd);
            memset(c, 0, sizeof(*c));
            continue;
        }

        char ip[INET_ADDRSTRLEN];
        inet_ntop(AF_INET, &peer.sin_addr, ip, sizeof(ip));
        printf("client fd %d connected: %s:%d\n", fd, ip, ntohs(peer.sin_port));
    }
}

int main(int argc, char *argv[])
{
    int port = (argc > 1) ? atoi(argv[1]) : 5555;
    setvbuf(stdout, NULL, _IOLBF, 0);   /* line-buffered even when piped */

    sigset_t mask;
    sigemptyset(&mask);
    sigaddset(&mask, SIGINT);
    sigaddset(&mask, SIGTERM);
    sigprocmask(SIG_BLOCK, &mask, NULL);
    int sfd = signalfd(-1, &mask, SFD_CLOEXEC | SFD_NONBLOCK);

    int lfd = tcp_listen(port);
    if (sfd < 0 || lfd < 0 || set_nonblock(lfd) != 0) {
        perror("setup");
        return 1;
    }

    g_epfd = epoll_create1(EPOLL_CLOEXEC);
    if (g_epfd < 0) {
        perror("epoll_create1");
        return 1;
    }

    static conn_t listener, sigconn;
    listener.kind = K_LISTEN;  listener.fd = lfd;
    sigconn.kind  = K_SIGNAL;  sigconn.fd  = sfd;
    if (ep_add(lfd, EPOLLIN, &listener) != 0 ||
        ep_add(sfd, EPOLLIN, &sigconn) != 0) {
        perror("epoll_ctl");
        return 1;
    }

    printf("epoll server on port %d (max %d clients)\n", port, MAX_CLIENTS);

    struct epoll_event evs[16];
    int running = 1;

    while (running) {
        int n = epoll_wait(g_epfd, evs, 16, -1);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            perror("epoll_wait");
            break;
        }

        for (int i = 0; i < n; i++) {
            conn_t *c = evs[i].data.ptr;
            uint32_t e = evs[i].events;

            switch (c->kind) {
            case K_FREE:
                break;                  /* slot was closed earlier in this batch */
            case K_LISTEN:
                on_accept(c->fd);
                break;

            case K_SIGNAL: {
                struct signalfd_siginfo si;
                while (read(c->fd, &si, sizeof(si)) == (ssize_t)sizeof(si))
                    ;
                printf("signal received, shutting down\n");
                running = 0;
                break;
            }

            case K_CLIENT:
                if (!c->in_use)
                    break;              /* closed earlier in this same batch */

                if (e & EPOLLIN) {
                    if (on_readable(c) != 0) {
                        close_client(c);
                        break;
                    }
                }
                if (e & EPOLLOUT) {
                    if (flush_out(c) != 0) {
                        close_client(c);
                        break;
                    }
                }
                if (e & (EPOLLERR | EPOLLHUP))
                    close_client(c);
                break;
            }
        }
    }

    for (int i = 0; i < MAX_CLIENTS; i++)
        if (g_clients[i].in_use)
            close_client(&g_clients[i]);
    close(lfd);
    close(sfd);
    close(g_epfd);
    return 0;
}
