#define _GNU_SOURCE
#include "elms_hcall.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/timerfd.h>
#include <sys/un.h>
#include <unistd.h>

#define HCALL_QCAP     5        /* 1 in-flight + 4 queued */
#define HCALL_MAX_REQ  4096
#define HCALL_MAX_RESP (220 * 1024)

typedef struct {
    uint8_t      *req;
    size_t        len;
    int           timeout_ms;
    elms_hcall_cb cb;
    void         *arg;
} hcall_item_t;

struct elms_hcall {
    elms_loop_t  *loop;
    char          sock_path[256];
    int           sfd;
    elms_watch_t *sw;
    int           tfd;
    elms_watch_t *tw;
    hcall_item_t  q[HCALL_QCAP];
    int           head, count;
    int           in_flight;
    int           closing;
    uint8_t      *rxbuf;
};

static void arm_timer(elms_hcall_t *h, int ms)
{
    struct itimerspec its;
    memset(&its, 0, sizeof(its));
    if (ms > 0) {
        its.it_value.tv_sec  = ms / 1000;
        its.it_value.tv_nsec = (long)(ms % 1000) * 1000000L;
    }
    (void)timerfd_settime(h->tfd, 0, &its, NULL);
}

static void drop_sock(elms_hcall_t *h)
{
    if (h->sw != NULL) {
        elms_loop_del(h->loop, h->sw);
        h->sw = NULL;
    }
    if (h->sfd >= 0) {
        close(h->sfd);
        h->sfd = -1;
    }
}

static void pump(elms_hcall_t *h);

static void finish_head(elms_hcall_t *h, int status, const uint8_t *resp, size_t n)
{
    if (h->count <= 0)
        return;
    hcall_item_t it = h->q[h->head];
    memset(&h->q[h->head], 0, sizeof(h->q[h->head]));
    h->head = (h->head + 1) % HCALL_QCAP;
    h->count--;
    h->in_flight = 0;
    arm_timer(h, 0);
    drop_sock(h);

    if (it.cb != NULL)
        it.cb(status, resp, n, it.arg);
    free(it.req);

    if (!h->closing && h->count > 0)
        pump(h);
}

static void on_sock(int fd, uint32_t events, void *arg)
{
    elms_hcall_t *h = arg;
    (void)events;

    if (!h->in_flight || h->count <= 0) {
        drop_sock(h);
        return;
    }

    ssize_t n = recv(fd, h->rxbuf, HCALL_MAX_RESP - 1, MSG_DONTWAIT);
    if (n < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
            return;
        finish_head(h, -3, NULL, 0);
        return;
    }
    if (n == 0) {
        finish_head(h, -3, NULL, 0);
        return;
    }
    h->rxbuf[n] = '\0';
    finish_head(h, 0, h->rxbuf, (size_t)n);
}

static void on_timeout(int fd, uint32_t events, void *arg)
{
    elms_hcall_t *h = arg;
    uint64_t exp;
    (void)events;
    (void)read(fd, &exp, sizeof(exp));

    if (h->in_flight && h->count > 0)
        finish_head(h, -2, NULL, 0);
}

static void pump(elms_hcall_t *h)
{
    while (!h->closing && !h->in_flight && h->count > 0) {
        hcall_item_t *it = &h->q[h->head];

        if (h->sock_path[0] == '\0') {
            finish_head(h, -3, NULL, 0);
            return;
        }

        int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
        if (fd < 0) {
            finish_head(h, -3, NULL, 0);
            return;
        }

        int sndbuf = HCALL_MAX_RESP;
        (void)setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &sndbuf, sizeof(sndbuf));

        struct sockaddr_un addr;
        memset(&addr, 0, sizeof(addr));
        addr.sun_family = AF_UNIX;
        if (strlen(h->sock_path) >= sizeof(addr.sun_path)) {
            close(fd);
            finish_head(h, -3, NULL, 0);
            return;
        }
        snprintf(addr.sun_path, sizeof(addr.sun_path), "%.107s", h->sock_path);

        if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
            close(fd);
            finish_head(h, -3, NULL, 0);
            return;
        }

        ssize_t w = send(fd, it->req, it->len, MSG_NOSIGNAL);
        if (w != (ssize_t)it->len) {
            close(fd);
            finish_head(h, -3, NULL, 0);
            return;
        }

        h->sfd = fd;
        h->sw = elms_loop_add(h->loop, fd, EPOLLIN, on_sock, h);
        if (h->sw == NULL) {
            drop_sock(h);
            finish_head(h, -3, NULL, 0);
            return;
        }

        h->in_flight = 1;
        arm_timer(h, it->timeout_ms > 0 ? it->timeout_ms : 3000);
    }
}

elms_hcall_t *elms_hcall_create(elms_loop_t *loop, const char *sock_path)
{
    if (loop == NULL)
        return NULL;

    elms_hcall_t *h = calloc(1, sizeof(*h));
    if (h == NULL)
        return NULL;

    h->loop = loop;
    h->sfd = -1;
    h->tfd = -1;
    if (sock_path != NULL)
        snprintf(h->sock_path, sizeof(h->sock_path), "%s", sock_path);

    h->rxbuf = malloc(HCALL_MAX_RESP);
    if (h->rxbuf == NULL) {
        free(h);
        return NULL;
    }

    h->tfd = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
    if (h->tfd < 0) {
        free(h->rxbuf);
        free(h);
        return NULL;
    }

    h->tw = elms_loop_add(loop, h->tfd, EPOLLIN, on_timeout, h);
    if (h->tw == NULL) {
        close(h->tfd);
        free(h->rxbuf);
        free(h);
        return NULL;
    }

    return h;
}

int elms_hcall_submit(elms_hcall_t *h, const void *req, size_t n, int timeout_ms,
                      elms_hcall_cb cb, void *arg)
{
    if (h == NULL || req == NULL || n == 0 || n > HCALL_MAX_REQ || cb == NULL)
        return -1;
    if (h->closing || h->count >= HCALL_QCAP)
        return -1;

    uint8_t *copy = malloc(n);
    if (copy == NULL)
        return -1;
    memcpy(copy, req, n);

    int tail = (h->head + h->count) % HCALL_QCAP;
    h->q[tail].req = copy;
    h->q[tail].len = n;
    h->q[tail].timeout_ms = timeout_ms;
    h->q[tail].cb = cb;
    h->q[tail].arg = arg;
    h->count++;

    if (!h->in_flight)
        pump(h);
    return 0;
}

int elms_hcall_pending(const elms_hcall_t *h)
{
    return h != NULL ? h->count : 0;
}

void elms_hcall_destroy(elms_hcall_t *h)
{
    if (h == NULL)
        return;
    h->closing = 1;
    drop_sock(h);
    if (h->tw != NULL) {
        elms_loop_del(h->loop, h->tw);
        h->tw = NULL;
    }
    if (h->tfd >= 0) {
        close(h->tfd);
        h->tfd = -1;
    }
    while (h->count > 0) {
        hcall_item_t it = h->q[h->head];
        h->head = (h->head + 1) % HCALL_QCAP;
        h->count--;
        if (it.cb != NULL)
            it.cb(-3, NULL, 0, it.arg);
        free(it.req);
    }
    free(h->rxbuf);
    free(h);
}
