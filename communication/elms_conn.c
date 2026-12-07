#define _GNU_SOURCE

#include "elms_conn.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

int elms_conn_init(elms_conn_t *c, int fd, size_t max_payload, size_t out_cap)
{
    if (c == NULL || fd < 0 || max_payload > ELMS_PROTO_HARD_MAX_PAYLOAD ||
        out_cap < ELMS_PROTO_OVERHEAD)
        return -1;

    memset(c, 0, sizeof(*c));
    c->fd = -1;

    c->in_cap = ELMS_PROTO_OVERHEAD + max_payload;
    c->in  = malloc(c->in_cap);
    c->out = malloc(out_cap);
    if (c->in == NULL || c->out == NULL) {
        free(c->in);
        free(c->out);
        memset(c, 0, sizeof(*c));
        c->fd = -1;
        return -1;
    }

    c->fd = fd;
    c->max_payload = max_payload;
    c->out_cap = out_cap;
    c->last_rx_ms = elms_now_ms();
    return 0;
}

void elms_conn_set_tls(elms_conn_t *c, elms_tls_conn_t *tls)
{
    if (c != NULL)
        c->tls = tls;
}

void elms_conn_close(elms_conn_t *c)
{
    if (c == NULL)
        return;
    if (c->tls != NULL)
        elms_tls_free(c->tls);
    if (c->fd >= 0)
        close(c->fd);
    free(c->in);
    free(c->out);
    memset(c, 0, sizeof(*c));
    c->fd = -1;
}

/* Remove the frame we returned last time. */
static void drop_consumed(elms_conn_t *c)
{
    if (c->consume == 0)
        return;
    memmove(c->in, c->in + c->consume, c->in_len - c->consume);
    c->in_len -= c->consume;
    c->consume = 0;
}

int elms_conn_send(elms_conn_t *c, uint8_t type, uint8_t flags,
                   uint32_t request_id, const void *payload, uint32_t len)
{
    if (c == NULL || c->fd < 0 || len > ELMS_PROTO_HARD_MAX_PAYLOAD)
        return ELMS_CONN_ERR;

    size_t total = ELMS_PROTO_OVERHEAD + (size_t)len;
    if (total > c->out_cap)
        return ELMS_CONN_ERR;           /* can never fit: not "too slow" */

    size_t pending = c->out_len - c->out_off;
    if (pending + total > c->out_cap)
        return ELMS_CONN_FULL;          /* might fit later: peer is too slow */

    if (c->out_len + total > c->out_cap) {      /* compact only when needed */
        memmove(c->out, c->out + c->out_off, pending);
        c->out_off = 0;
        c->out_len = pending;
    }

    int n = elms_proto_encode(c->out + c->out_len, c->out_cap - c->out_len,
                              type, flags, request_id, payload, len);
    if (n < 0)
        return ELMS_CONN_ERR;

    c->out_len += (size_t)n;
    return ELMS_CONN_OK;
}

int elms_conn_flush(elms_conn_t *c, int *pending)
{
    if (c == NULL || c->fd < 0)
        return ELMS_CONN_ERR;

    while (c->out_off < c->out_len) {
        ssize_t w;
        if (c->tls != NULL) {
            int want_io = 0;
            w = elms_tls_write(c->tls, c->out + c->out_off, c->out_len - c->out_off, &want_io);
            if (w < 0) {
                if (want_io)
                    break;
                return ELMS_CONN_ERR;
            }
        } else {
            w = send(c->fd, c->out + c->out_off,
                     c->out_len - c->out_off, MSG_NOSIGNAL);
            if (w < 0) {
                if (errno == EINTR)
                    continue;
                if (errno == EAGAIN || errno == EWOULDBLOCK)
                    break;              /* socket full: wait for "writable" */
                return ELMS_CONN_ERR;
            }
        }
        c->out_off += (size_t)w;
    }

    int left = (c->out_off < c->out_len);
    if (!left)
        c->out_off = c->out_len = 0;
    if (pending != NULL)
        *pending = left;
    return ELMS_CONN_OK;
}

int elms_conn_out_pending(const elms_conn_t *c)
{
    return c != NULL && c->out_off < c->out_len;
}

int elms_conn_fill(elms_conn_t *c)
{
    if (c == NULL || c->fd < 0)
        return ELMS_CONN_ERR;

    drop_consumed(c);

    size_t room = c->in_cap - c->in_len;
    if (room == 0)
        return ELMS_CONN_OK;            /* caller must take frames out first */

    ssize_t n;
    if (c->tls != NULL) {
        int want_io = 0;
        n = elms_tls_read(c->tls, c->in + c->in_len, room, &want_io);
        if (n < 0) {
            if (want_io)
                return ELMS_CONN_OK;
            return ELMS_CONN_ERR;
        }
        if (n == 0)
            return ELMS_CONN_CLOSED;
    } else {
        n = recv(c->fd, c->in + c->in_len, room, 0);
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
                return ELMS_CONN_OK;
            return ELMS_CONN_ERR;
        }
        if (n == 0)
            return ELMS_CONN_CLOSED;
    }

    c->in_len += (size_t)n;
    c->last_rx_ms = elms_now_ms();
    return ELMS_CONN_OK;
}

int elms_conn_next(elms_conn_t *c, elms_msg_t *msg)
{
    if (c == NULL || msg == NULL || c->fd < 0)
        return ELMS_PROTO_BAD_ARG;

    drop_consumed(c);

    size_t used = 0;
    int r = elms_proto_decode(c->in, c->in_len, c->max_payload, msg, &used);
    if (r == ELMS_PROTO_OK)
        c->consume = used;
    return r;
}
