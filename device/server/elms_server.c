#define _GNU_SOURCE

#include "elms_server.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/timerfd.h>
#include <unistd.h>

struct elms_client {
    elms_conn_t          conn;
    elms_server_t       *srv;
    elms_watch_t        *watch;
    int                  slot;
    int                  want_out;
    long long            accept_ms;
    int                  closing;
    elms_close_reason_t  reason;
    char                 peer[INET_ADDRSTRLEN + 8];
    void                *user;
};

struct elms_server {
    elms_loop_t       *loop;
    elms_server_cfg_t  cfg;
    int                lfd;
    int                tfd;
    int                port;
    long long          accept_ms;
    elms_watch_t      *lwatch;
    elms_watch_t      *twatch;
    elms_client_t    **clients;
    int                nclients;
};

static int listen_socket(const char *ip, int port, int *bound_port)
{
    int fd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return -1;

    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));

    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port   = htons((uint16_t)port);
    if (ip == NULL) {
        a.sin_addr.s_addr = htonl(INADDR_ANY);
    } else if (inet_pton(AF_INET, ip, &a.sin_addr) != 1) {
        close(fd);
        return -1;
    }

    if (bind(fd, (struct sockaddr *)&a, sizeof(a)) < 0 || listen(fd, 16) < 0) {
        close(fd);
        return -1;
    }

    socklen_t len = sizeof(a);
    if (getsockname(fd, (struct sockaddr *)&a, &len) < 0) {
        close(fd);
        return -1;
    }
    *bound_port = ntohs(a.sin_port);
    return fd;
}

static void mark_close(elms_client_t *c, elms_close_reason_t why)
{
    if (!c->closing) {                  /* the first reason wins */
        c->closing = 1;
        c->reason = why;
    }
}

static void update_interest(elms_client_t *c, int pending)
{
    if (pending == c->want_out)
        return;
    c->want_out = pending;
    if (elms_loop_mod(c->srv->loop, c->watch,
                      EPOLLIN | (pending ? EPOLLOUT : 0)) != 0)
        mark_close(c, ELMS_CLOSE_IO);
}

static void flush_client(elms_client_t *c)
{
    int pending = 0;

    if (elms_conn_flush(&c->conn, &pending) != ELMS_CONN_OK) {
        mark_close(c, ELMS_CLOSE_IO);
        return;
    }
    update_interest(c, pending);
}

static void destroy_client(elms_client_t *c)
{
    elms_server_t *s = c->srv;

    if (s->cfg.on_close != NULL)
        s->cfg.on_close(c, c->reason, s->cfg.arg);

    elms_loop_del(s->loop, c->watch);   /* BEFORE the fd is closed */
    elms_conn_close(&c->conn);

    int last = --s->nclients;           /* swap-remove from the table */
    s->clients[c->slot] = s->clients[last];
    s->clients[c->slot]->slot = c->slot;
    s->clients[last] = NULL;
    free(c);
}





int elms_server_broadcast(elms_server_t *s, uint8_t type, uint8_t flags,
                          uint32_t request_id, const void *payload, uint32_t len)
{
    int sent = 0;

    for (int i = 0; i < s->nclients; i++)       /* send never destroys a client */
        if (elms_client_send(s->clients[i], type, flags, request_id,
                             payload, len) == ELMS_CONN_OK)
            sent++;
    return sent;
}

int elms_client_send(elms_client_t *c, uint8_t type, uint8_t flags,
                     uint32_t request_id, const void *payload, uint32_t len)
{
    if (c == NULL || c->closing)
        return ELMS_CONN_ERR;

    int r = elms_conn_send(&c->conn, type, flags, request_id, payload, len);
    if (r == ELMS_CONN_FULL)
        mark_close(c, ELMS_CLOSE_SLOW);
    else if (r == ELMS_CONN_OK)
        flush_client(c);
    return r;
}

void elms_client_close(elms_client_t *c)
{
    if (c != NULL)
        mark_close(c, ELMS_CLOSE_SERVER);
}

static void handle_msg(elms_client_t *c, const elms_msg_t *m)
{
    if (m->type == ELMS_MSG_PING) {     /* keepalive: never reaches the app */
        elms_client_send(c, ELMS_MSG_PONG, ELMS_FLAG_RESPONSE,
                         m->request_id, m->payload, m->payload_len);
        return;
    }
    if (c->srv->cfg.on_message != NULL)
        c->srv->cfg.on_message(c, m, c->srv->cfg.arg);
}

static void drain_frames(elms_client_t *c)
{
    elms_msg_t m;

    while (!c->closing) {
        int r = elms_conn_next(&c->conn, &m);
        if (r == ELMS_PROTO_NEED_MORE)
            break;
        if (r != ELMS_PROTO_OK) {
            mark_close(c, ELMS_CLOSE_PROTOCOL);
            break;
        }
        handle_msg(c, &m);
    }
}

static void on_client_event(int fd, uint32_t ev, void *arg)
{
    (void)fd;
    elms_client_t *c = arg;

    if (c->conn.tls != NULL && !elms_tls_handshake_done(c->conn.tls)) {
        int hr = elms_tls_handshake(c->conn.tls);
        if (hr == ELMS_TLS_WANT_IO)
            return;
        if (hr != ELMS_TLS_OK) {
            mark_close(c, ELMS_CLOSE_PROTOCOL);
            destroy_client(c);
            return;
        }
        c->conn.last_rx_ms = elms_now_ms();
    }

    if (ev & EPOLLIN) {
        int r = elms_conn_fill(&c->conn);
        if (r == ELMS_CONN_CLOSED)
            mark_close(c, ELMS_CLOSE_PEER);
        else if (r != ELMS_CONN_OK)
            mark_close(c, ELMS_CLOSE_IO);
        else
            drain_frames(c);
    }
    if (!c->closing && (ev & EPOLLOUT))
        flush_client(c);
    if (!c->closing && (ev & (EPOLLERR | EPOLLHUP)))
        mark_close(c, ELMS_CLOSE_PEER);

    if (c->closing)
        destroy_client(c);              /* c is gone after this line */
}

static void on_listen_event(int fd, uint32_t ev, void *arg)
{
    (void)ev;
    elms_server_t *s = arg;

    for (;;) {
        struct sockaddr_in peer;
        socklen_t plen = sizeof(peer);

        int cfd = accept4(fd, (struct sockaddr *)&peer, &plen,
                          SOCK_NONBLOCK | SOCK_CLOEXEC);
        if (cfd < 0) {
            if (errno == EINTR)
                continue;
            return;                     /* EAGAIN: nothing more to accept */
        }

        int one = 1;
        setsockopt(cfd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));









        if (s->nclients >= s->cfg.max_clients) {
            close(cfd);                 /* full: the client sees an immediate EOF */
            continue;
        }

        elms_client_t *c = calloc(1, sizeof(*c));
        if (c == NULL) {
            close(cfd);
            continue;
        }
        if (elms_conn_init(&c->conn, cfd, s->cfg.max_request_payload,
                           s->cfg.out_cap) != 0) {
            close(cfd);
            free(c);
            continue;
        }
        if (s->cfg.tls_ctx != NULL) {
            elms_tls_conn_t *tc = elms_tls_attach(s->cfg.tls_ctx, cfd);
            if (tc == NULL) {
                elms_conn_close(&c->conn);
                free(c);
                continue;
            }
            elms_conn_set_tls(&c->conn, tc);
        }

        c->srv = s;
        c->accept_ms = elms_now_ms();
        char ip[INET_ADDRSTRLEN];
        inet_ntop(AF_INET, &peer.sin_addr, ip, sizeof(ip));
        snprintf(c->peer, sizeof(c->peer), "%s:%d", ip, ntohs(peer.sin_port));

        c->watch = elms_loop_add(s->loop, cfd, EPOLLIN, on_client_event, c);
        if (c->watch == NULL) {
            elms_conn_close(&c->conn);
            free(c);
            continue;
        }

        c->slot = s->nclients;
        s->clients[s->nclients++] = c;
        if (s->cfg.on_connect != NULL)
            s->cfg.on_connect(c, s->cfg.arg);
    }
}

static void on_timer_event(int fd, uint32_t ev, void *arg)
{
    (void)ev;
    elms_server_t *s = arg;

    uint64_t expirations;
    ssize_t r = read(fd, &expirations, sizeof(expirations));   /* re-arm */
    (void)r;

    long long now = elms_now_ms();
    for (int i = s->nclients - 1; i >= 0; i--) {   /* downward: swap-remove safe */
        elms_client_t *c = s->clients[i];

        if (!c->closing && c->conn.tls != NULL && !elms_tls_handshake_done(c->conn.tls) &&
            now - c->accept_ms > s->cfg.handshake_timeout_ms)
            mark_close(c, ELMS_CLOSE_PROTOCOL);
        if (!c->closing && s->cfg.idle_timeout_ms > 0 &&
            now - c->conn.last_rx_ms > s->cfg.idle_timeout_ms)
            mark_close(c, ELMS_CLOSE_IDLE);
        if (c->closing)
            destroy_client(c);
    }
}

elms_server_t *elms_server_create(elms_loop_t *loop, const elms_server_cfg_t *cfg)
{
    struct itimerspec its;

    if (loop == NULL || cfg == NULL || cfg->on_message == NULL ||
        cfg->port < 0 || cfg->port > 65535)
        return NULL;

    elms_server_t *s = calloc(1, sizeof(*s));
    if (s == NULL)
        return NULL;
    s->loop = loop;
    s->cfg  = *cfg;
    s->lfd  = -1;
    s->tfd  = -1;

    if (s->cfg.max_clients <= 0)
        s->cfg.max_clients = 8;
    if (s->cfg.max_request_payload == 0)
        s->cfg.max_request_payload = 4096;
    if (s->cfg.out_cap == 0)
        s->cfg.out_cap = 2 * (ELMS_PROTO_OVERHEAD + 256 * 1024);
    if (s->cfg.sweep_ms <= 0)
        s->cfg.sweep_ms = 1000;
    if (s->cfg.handshake_timeout_ms <= 0)
        s->cfg.handshake_timeout_ms = 3000;

    s->clients = calloc((size_t)s->cfg.max_clients, sizeof(*s->clients));
    s->lfd = listen_socket(cfg->bind_ip, cfg->port, &s->port);
    s->tfd = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
    if (s->clients == NULL || s->lfd < 0 || s->tfd < 0)
        goto fail;

    memset(&its, 0, sizeof(its));
    its.it_interval.tv_sec  = s->cfg.sweep_ms / 1000;
    its.it_interval.tv_nsec = (long)(s->cfg.sweep_ms % 1000) * 1000000L;
    its.it_value = its.it_interval;
    if (timerfd_settime(s->tfd, 0, &its, NULL) != 0)
        goto fail;

    s->lwatch = elms_loop_add(loop, s->lfd, EPOLLIN, on_listen_event, s);
    s->twatch = elms_loop_add(loop, s->tfd, EPOLLIN, on_timer_event, s);
    if (s->lwatch == NULL || s->twatch == NULL)
        goto fail;
    return s;

fail:
    elms_server_destroy(s);
    return NULL;
}

void elms_server_destroy(elms_server_t *s)
{
    if (s == NULL)
        return;

    while (s->nclients > 0) {
        elms_client_t *c = s->clients[s->nclients - 1];
        mark_close(c, ELMS_CLOSE_SERVER);
        destroy_client(c);
    }
    elms_loop_del(s->loop, s->lwatch);
    elms_loop_del(s->loop, s->twatch);
    if (s->lfd >= 0)
        close(s->lfd);
    if (s->tfd >= 0)
        close(s->tfd);
    free(s->clients);
    free(s);
}

int elms_server_port(const elms_server_t *s)
{
    return s->port;
}

int elms_server_client_count(const elms_server_t *s)
{
    return s->nclients;
}

const char *elms_client_peer(const elms_client_t *c)
{
    return c->peer;
}

void elms_client_set_user(elms_client_t *c, void *user)
{
    c->user = user;
}

void *elms_client_user(const elms_client_t *c)
{
    return c->user;
}

const char *elms_close_reason_str(elms_close_reason_t why)
{
    switch (why) {
    case ELMS_CLOSE_PEER:     return "peer";
    case ELMS_CLOSE_PROTOCOL: return "protocol";
    case ELMS_CLOSE_IDLE:     return "idle";
    case ELMS_CLOSE_SLOW:     return "slow";
    case ELMS_CLOSE_IO:       return "io";
    case ELMS_CLOSE_SERVER:   return "server";
    default:                  return "unknown";
    }
}

int elms_client_peer_cn(const elms_client_t *c, char *out, size_t cap)
{
    if (c == NULL || c->conn.tls == NULL)
        return -1;
    return elms_tls_peer_cn(c->conn.tls, out, cap);
}

void elms_server_for_each_client(elms_server_t *s, void (*fn)(elms_client_t *c, void *arg), void *arg)
{
    if (s == NULL || fn == NULL)
        return;
    for (int i = s->nclients - 1; i >= 0; i--) {
        elms_client_t *c = s->clients[i];
        fn(c, arg);
        if (c->closing)
            destroy_client(c);
    }
}
