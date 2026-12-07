#ifndef ELMS_CONN_H
#define ELMS_CONN_H

#include <stddef.h>
#include <stdint.h>

#include "elms_proto.h"
#include "elms_time.h"
#include "elms_tls.h"

#define ELMS_CONN_OK       0
#define ELMS_CONN_CLOSED   1        /* peer closed the connection cleanly */
#define ELMS_CONN_ERR     (-1)
#define ELMS_CONN_FULL    (-2)      /* output buffer full: the peer is too slow */

typedef struct {
    int       fd;                   /* owned: closed by elms_conn_close */
    size_t    max_payload;          /* limit for INCOMING frames */
    uint8_t  *in;
    size_t    in_len, in_cap;
    size_t    consume;              /* bytes of the last returned frame */
    uint8_t  *out;
    size_t    out_off, out_len, out_cap;
    long long last_rx_ms;           /* for idle timeouts */
    elms_tls_conn_t *tls;           /* optional TLS wrapper */
} elms_conn_t;

void elms_conn_set_tls(elms_conn_t *c, elms_tls_conn_t *tls);

/* Takes ownership of fd (which should be non-blocking). Returns 0, or -1 on
 * bad arguments or out of memory (then the caller still owns fd). */
int  elms_conn_init(elms_conn_t *c, int fd, size_t max_payload, size_t out_cap);

/* Closes the fd and frees the buffers. Safe to call twice. */
void elms_conn_close(elms_conn_t *c);

/* Queue one frame. ELMS_CONN_OK, ELMS_CONN_FULL or ELMS_CONN_ERR. */
int  elms_conn_send(elms_conn_t *c, uint8_t type, uint8_t flags,
                    uint32_t request_id, const void *payload, uint32_t len);

/* Write as much queued data as the socket takes. *pending is set to 1 if
 * bytes remain (then wait for "writable"). Returns OK or ERR. */
int  elms_conn_flush(elms_conn_t *c, int *pending);

int  elms_conn_out_pending(const elms_conn_t *c);

/* One recv(). OK (maybe nothing new), CLOSED (peer closed) or ERR. */
int  elms_conn_fill(elms_conn_t *c);

/* Next complete frame. ELMS_PROTO_OK: msg->payload stays valid until the next
 * call to elms_conn_next or elms_conn_fill. ELMS_PROTO_NEED_MORE: wait.
 * Negative: protocol violation, close the connection. */
int  elms_conn_next(elms_conn_t *c, elms_msg_t *msg);

#endif /* ELMS_CONN_H */
