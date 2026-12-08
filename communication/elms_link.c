#define _GNU_SOURCE

#include "elms_link.h"
#include "elms_json.h"

#include <arpa/inet.h>
#include <errno.h>
#include <limits.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define CONTINUE  (-100)            /* internal: keep waiting */
#define OUT_CAP   (64 * 1024)

struct elms_link {
    elms_link_cfg_t   cfg;
    char              ip[INET_ADDRSTRLEN];
    char              ca_file[256];
    char              cert_file[256];
    char              key_file[256];
    char              auth_token[132];
    elms_tls_ctx_t   *tls_ctx;
    elms_conn_t       conn;
    int               up;
    uint32_t          next_id;
    long long         next_try_ms;
    long long         last_ping_ms;
    int               failures;
    uint32_t          rng;
    elms_link_stats_t st;
};

static uint32_t rnd32(uint32_t *s)
{
    uint32_t x = *s;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return *s = x;
}

static void drop(elms_link_t *l)
{
    if (l->up) {                    /* never close a conn that is not open */
        elms_conn_close(&l->conn);
        l->up = 0;
    }
}

elms_link_t *elms_link_create(const elms_link_cfg_t *cfg)
{
    struct in_addr tmp;

    if (cfg == NULL || cfg->ip == NULL || cfg->port < 1 || cfg->port > 65535 ||
        inet_pton(AF_INET, cfg->ip, &tmp) != 1)
        return NULL;

    elms_link_t *l = calloc(1, sizeof(*l));
    if (l == NULL)
        return NULL;

    l->cfg = *cfg;
    snprintf(l->ip, sizeof(l->ip), "%s", cfg->ip);
    l->cfg.ip = l->ip;
    if (cfg->ca_file != NULL)   { snprintf(l->ca_file, sizeof(l->ca_file), "%s", cfg->ca_file);     l->cfg.ca_file = l->ca_file; }
    if (cfg->cert_file != NULL) { snprintf(l->cert_file, sizeof(l->cert_file), "%s", cfg->cert_file); l->cfg.cert_file = l->cert_file; }
    if (cfg->key_file != NULL)  { snprintf(l->key_file, sizeof(l->key_file), "%s", cfg->key_file);   l->cfg.key_file = l->key_file; }
    if (cfg->auth_token != NULL){ snprintf(l->auth_token, sizeof(l->auth_token), "%s", cfg->auth_token); l->cfg.auth_token = l->auth_token; }
    if (l->cfg.tls_enabled) {
        elms_tls_cfg_t tc = { 0, l->cfg.ca_file, l->cfg.cert_file, l->cfg.key_file, l->cfg.ca_file != NULL };
        l->tls_ctx = elms_tls_ctx_create(&tc);
        if (l->tls_ctx == NULL) {
            free(l);
            return NULL;
        }
    }

    if (l->cfg.connect_timeout_ms <= 0)  l->cfg.connect_timeout_ms = 3000;
    if (l->cfg.request_timeout_ms <= 0)  l->cfg.request_timeout_ms = 5000;
    if (l->cfg.max_response_payload == 0)
        l->cfg.max_response_payload = 256 * 1024;
    if (l->cfg.max_response_payload > ELMS_PROTO_HARD_MAX_PAYLOAD)
        l->cfg.max_response_payload = ELMS_PROTO_HARD_MAX_PAYLOAD;
    if (l->cfg.keepalive_ms <= 0)        l->cfg.keepalive_ms = 10000;
    if (l->cfg.dead_ms <= l->cfg.keepalive_ms)
        l->cfg.dead_ms = 3 * l->cfg.keepalive_ms;
    if (l->cfg.backoff_base_ms <= 0)     l->cfg.backoff_base_ms = 500;
    if (l->cfg.backoff_max_ms < l->cfg.backoff_base_ms)
        l->cfg.backoff_max_ms = (l->cfg.backoff_base_ms > 8000)
                                    ? l->cfg.backoff_base_ms : 8000;

    l->conn.fd = -1;
    l->next_id = 1;
    l->rng = (uint32_t)getpid() * 2654435761u ^ (uint32_t)elms_now_ms();
    if (l->rng == 0)
        l->rng = 1;
    return l;
}

void elms_link_destroy(elms_link_t *l)
{
    if (l == NULL)
        return;
    drop(l);
    elms_tls_ctx_destroy(l->tls_ctx);
    free(l);
}

int elms_link_connected(const elms_link_t *l)
{
    return l != NULL && l->up;
}

void elms_link_close(elms_link_t *l)
{
    if (l != NULL)
        drop(l);
}

static int connect_with_timeout(const char *ip, int port, int timeout_ms)
{
    int fd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return -1;

    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port = htons((uint16_t)port);
    if (inet_pton(AF_INET, ip, &a.sin_addr) != 1) {
        close(fd);
        return -1;
    }

    if (connect(fd, (struct sockaddr *)&a, sizeof(a)) != 0) {
        if (errno != EINPROGRESS) {
            close(fd);
            return -1;
        }

        struct pollfd p = { .fd = fd, .events = POLLOUT };
        int pr;
        do {
            pr = poll(&p, 1, timeout_ms);
        } while (pr < 0 && errno == EINTR);
        if (pr <= 0) {                          /* timeout or poll error */
            close(fd);
            return -1;
        }

        int err = 0;
        socklen_t el = sizeof(err);
        if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &el) != 0 || err != 0) {
            close(fd);
            return -1;
        }
    }

    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    return fd;
}

static int backoff_ms(elms_link_t *l)
{
    long long d = l->cfg.backoff_base_ms;

    for (int i = 1; i < l->failures && d < l->cfg.backoff_max_ms; i++)
        d *= 2;
    if (d > l->cfg.backoff_max_ms)
        d = l->cfg.backoff_max_ms;              /* cap first, then jitter */

    long long span = d / 5;
    if (span > 0)
        d = d - span + (long long)(rnd32(&l->rng) % (uint32_t)(2 * span + 1));
    return (int)d;
}

int elms_link_ensure(elms_link_t *l, int *retry_in_ms)
{
    if (retry_in_ms != NULL)
        *retry_in_ms = 0;
    if (l == NULL)
        return ELMS_LINK_ERR;
    if (l->up)
        return ELMS_LINK_OK;

    long long now = elms_now_ms();
    if (now < l->next_try_ms) {
        if (retry_in_ms != NULL)
            *retry_in_ms = (int)(l->next_try_ms - now);
        return ELMS_LINK_WAIT;
    }

    int fd = connect_with_timeout(l->cfg.ip, l->cfg.port,
                                  l->cfg.connect_timeout_ms);
    if (fd >= 0 && elms_conn_init(&l->conn, fd, l->cfg.max_response_payload,
                                  OUT_CAP) != 0) {
        close(fd);
        fd = -1;
    }
    if (fd >= 0 && l->tls_ctx != NULL) {
        elms_tls_conn_t *tc = elms_tls_attach(l->tls_ctx, fd);
        if (tc == NULL) {
            elms_conn_close(&l->conn);
            fd = -1;
        } else {
            elms_conn_set_tls(&l->conn, tc);
            long long hs_end = elms_now_ms() + l->cfg.connect_timeout_ms;
            for (;;) {
                int hr = elms_tls_handshake(tc);
                if (hr == ELMS_TLS_OK)
                    break;
                if (hr != ELMS_TLS_WANT_IO || elms_now_ms() >= hs_end) {
                    elms_conn_close(&l->conn);
                    fd = -1;
                    break;
                }
                struct pollfd p = { .fd = fd, .events = POLLIN | POLLOUT };
                (void)poll(&p, 1, 20);
            }
        }
    }

    if (fd < 0) {
        l->conn.fd = -1;
        l->failures++;
        int delay = backoff_ms(l);
        l->next_try_ms = elms_now_ms() + delay;
        if (retry_in_ms != NULL)
            *retry_in_ms = delay;
        return ELMS_LINK_ERR;
    }

    l->up = 1;
    l->failures = 0;
    l->next_try_ms = 0;
    l->last_ping_ms = 0;
    l->st.connects++;

    if (l->auth_token[0] != '\0') {
        char req[256], resp[256];
        uint32_t rlen = 0;
        elms_jw_t w;
        elms_jw_init(&w, req, sizeof(req));
        elms_jw_obj_begin(&w);
        elms_jw_kstr(&w, "token", l->auth_token);
        elms_jw_kstr(&w, "client", "elms-cli");
        elms_jw_obj_end(&w);
        int qn = elms_jw_finish(&w);
        int arc = (qn <= 0) ? ELMS_LINK_ERR
                : elms_link_request(l, ELMS_MSG_AUTH, req, (uint32_t)qn,
                                    resp, sizeof(resp), &rlen);
        if (arc != ELMS_LINK_OK) {
            drop(l);
            return (arc == ELMS_LINK_REMOTE) ? ELMS_LINK_REMOTE : ELMS_LINK_ERR;
        }
    }
    return ELMS_LINK_OK;
}

static int handle_frame(elms_link_t *l, const elms_msg_t *m, uint32_t want_id,
                        void *resp, size_t resp_cap, uint32_t *resp_len)
{
    int is_wanted = (want_id != 0 && m->request_id == want_id);

    if (m->type == ELMS_MSG_PONG && !is_wanted) {   /* keepalive answer */
        l->st.pongs_received++;
        return CONTINUE;
    }
    if (m->type == ELMS_MSG_PING) {                 /* the peer checks on us */
        elms_conn_send(&l->conn, ELMS_MSG_PONG, ELMS_FLAG_RESPONSE,
                       m->request_id, m->payload, m->payload_len);
        return CONTINUE;
    }

    if (m->flags & ELMS_FLAG_RESPONSE) {
        if (!is_wanted) {                           /* a late or unknown reply */
            l->st.stale_replies++;
            return CONTINUE;
        }
        if (m->payload_len > resp_cap)
            return ELMS_LINK_TOOBIG;                /* frame consumed, link fine */
        if (m->payload_len > 0)
            memcpy(resp, m->payload, m->payload_len);
        if (resp_len != NULL)
            *resp_len = m->payload_len;
        return (m->type == ELMS_MSG_ERROR) ? ELMS_LINK_REMOTE : ELMS_LINK_OK;
    }

    if (m->type == ELMS_MSG_EVENT) {
        l->st.events++;
        if (l->cfg.on_event != NULL)
            l->cfg.on_event(m, l->cfg.arg);
    }
    return CONTINUE;
}

/* Run until the wanted reply arrives, or the deadline passes. With
 * want_id == 0 nothing is wanted: reaching the deadline is success. */
static int pump(elms_link_t *l, long long deadline, uint32_t want_id,
                void *resp, size_t resp_cap, uint32_t *resp_len)
{
    for (;;) {
        for (;;) {                                  /* 1. frames already buffered */
            elms_msg_t m;
            int r = elms_conn_next(&l->conn, &m);

            if (r == ELMS_PROTO_NEED_MORE)
                break;
            if (r != ELMS_PROTO_OK) {
                drop(l);
                return ELMS_LINK_PROTOCOL;
            }
            int rc = handle_frame(l, &m, want_id, resp, resp_cap, resp_len);
            if (rc != CONTINUE)
                return rc;
        }

        long long now = elms_now_ms();              /* 2. timers */
        long long last_rx = l->conn.last_rx_ms;

        if (now - last_rx >= l->cfg.dead_ms) {
            drop(l);
            return ELMS_LINK_CLOSED;
        }

        long long ping_base = (last_rx > l->last_ping_ms) ? last_rx : l->last_ping_ms;
        if (now - ping_base >= l->cfg.keepalive_ms) {
            if (elms_conn_send(&l->conn, ELMS_MSG_PING, 0, 0, NULL, 0) == ELMS_CONN_OK)
                l->st.pings_sent++;
            l->last_ping_ms = now;                  /* even on failure: no busy loop */
            ping_base = now;
        }

        int pending = 0;                            /* 3. push out what is queued */
        if (elms_conn_flush(&l->conn, &pending) != ELMS_CONN_OK) {
            drop(l);
            return ELMS_LINK_CLOSED;
        }

        if (now >= deadline)
            return (want_id != 0) ? ELMS_LINK_TIMEOUT : ELMS_LINK_OK;

        long long wake = deadline;                  /* 4. sleep until the next thing */
        long long t = last_rx + l->cfg.dead_ms;
        if (t < wake)
            wake = t;
        t = ping_base + l->cfg.keepalive_ms;
        if (t < wake)
            wake = t;
        long long left = wake - now;
        if (left < 0)
            left = 0;
        if (left > INT_MAX)
            left = INT_MAX;

        struct pollfd p = { .fd = l->conn.fd,
                            .events = (short)(POLLIN | (pending ? POLLOUT : 0)) };
        int pr = poll(&p, 1, (int)left);
        if (pr < 0) {
            if (errno == EINTR)
                continue;
            drop(l);
            return ELMS_LINK_CLOSED;
        }
        if (pr > 0 && elms_conn_fill(&l->conn) != ELMS_CONN_OK) {
            drop(l);                                /* peer closed, or an error */
            return ELMS_LINK_CLOSED;
        }
    }
}

int elms_link_request(elms_link_t *l, uint8_t type, const void *req,
                      uint32_t req_len, void *resp, size_t resp_cap,
                      uint32_t *resp_len)
{
    if (resp_len != NULL)
        *resp_len = 0;
    if (l == NULL || (req == NULL && req_len != 0) ||
        req_len > ELMS_LINK_MAX_REQUEST)
        return ELMS_LINK_ERR;
    if (!l->up)
        return ELMS_LINK_CLOSED;

    uint32_t id = l->next_id++;
    if (l->next_id == 0)
        l->next_id = 1;                             /* 0 means "no request" */

    if (elms_conn_send(&l->conn, type, 0, id, req, req_len) != ELMS_CONN_OK)
        return ELMS_LINK_ERR;
    l->st.requests++;

    return pump(l, elms_now_ms() + l->cfg.request_timeout_ms, id,
                resp, resp_cap, resp_len);
}

int elms_link_wait(elms_link_t *l, int timeout_ms)
{
    if (l == NULL || timeout_ms < 0)
        return ELMS_LINK_ERR;
    if (!l->up)
        return ELMS_LINK_CLOSED;
    return pump(l, elms_now_ms() + timeout_ms, 0, NULL, 0, NULL);
}

void elms_link_stats(const elms_link_t *l, elms_link_stats_t *out)
{
    if (l == NULL || out == NULL)
        return;
    *out = l->st;
    out->connect_failures = (unsigned)l->failures;
}

const char *elms_link_strerror(int code)
{
    switch (code) {
    case ELMS_LINK_OK:        return "ok";
    case ELMS_LINK_ERR:       return "error";
    case ELMS_LINK_TIMEOUT:   return "timeout";
    case ELMS_LINK_CLOSED:    return "connection lost";
    case ELMS_LINK_PROTOCOL:  return "protocol violation";
    case ELMS_LINK_REMOTE:    return "refused by the agent";
    case ELMS_LINK_TOOBIG:    return "reply too big";
    case ELMS_LINK_WAIT:      return "retry later";
    default:                  return "unknown";
    }
}
