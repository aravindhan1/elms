#ifndef ELMS_LINK_H
#define ELMS_LINK_H

#include <stddef.h>
#include <stdint.h>

#include "elms_conn.h"
#include "elms_proto.h"
#include "elms_tls.h"
#include "elms_tls.h"

#define ELMS_LINK_OK         0
#define ELMS_LINK_ERR       (-1)    /* bad argument, or a connect attempt failed */
#define ELMS_LINK_TIMEOUT   (-2)    /* no reply in time; the link stays usable */
#define ELMS_LINK_CLOSED    (-3)    /* connection lost: call elms_link_ensure */
#define ELMS_LINK_PROTOCOL  (-4)    /* the peer broke the protocol: link dropped */
#define ELMS_LINK_REMOTE    (-5)    /* the peer answered with an ERROR frame */
#define ELMS_LINK_TOOBIG    (-6)    /* reply larger than resp_cap */
#define ELMS_LINK_WAIT       1      /* ensure(): too early to try again */

#define ELMS_LINK_MAX_REQUEST 4096u /* what an agent accepts */

typedef struct elms_link elms_link_t;

typedef struct {
    const char *ip;                 /* dotted IPv4 */
    int         port;
    int         connect_timeout_ms; /* 0 = 3000 */
    int         request_timeout_ms; /* 0 = 5000 */
    size_t      max_response_payload; /* 0 = 256 KB */
    int         keepalive_ms;       /* 0 = 10000: PING after this much silence */
    int         dead_ms;            /* 0 = 3 x keepalive: no bytes at all => dead */
    int         backoff_base_ms;    /* 0 = 500 */
    int         backoff_max_ms;     /* 0 = 8000 (the centre; jitter adds 20%) */
    int         tls_enabled;
    const char *ca_file;
    const char *cert_file;
    const char *key_file;
    const char *auth_token;
    /* Called for every EVENT frame. NOT re-entrant: do not call back into the
     * link from here. msg->payload is valid only during the call. */
    void      (*on_event)(const elms_msg_t *msg, void *arg);
    void       *arg;
} elms_link_cfg_t;

typedef struct {
    unsigned requests, pings_sent, pongs_received, events, stale_replies;
    unsigned connects;
    unsigned connect_failures;      /* consecutive, reset on success */
} elms_link_stats_t;

elms_link_t *elms_link_create(const elms_link_cfg_t *cfg);  /* not connected yet */
void elms_link_destroy(elms_link_t *l);
int  elms_link_connected(const elms_link_t *l);
void elms_link_close(elms_link_t *l);                       /* drop the connection */

/* ELMS_LINK_OK: connected. ELMS_LINK_ERR: the attempt failed. ELMS_LINK_WAIT:
 * too early. In the last two cases *retry_in_ms says when to call again. */
int  elms_link_ensure(elms_link_t *l, int *retry_in_ms);

/* Send one request and wait for the reply with the same request_id.
 * OK: reply copied to resp. REMOTE: an ERROR frame, also copied. */
int  elms_link_request(elms_link_t *l, uint8_t type, const void *req,
                       uint32_t req_len, void *resp, size_t resp_cap,
                       uint32_t *resp_len);

/* Wait up to timeout_ms, delivering events and keeping the link alive.
 * OK: the time passed normally. CLOSED: the link was lost meanwhile. */
int  elms_link_wait(elms_link_t *l, int timeout_ms);

void elms_link_stats(const elms_link_t *l, elms_link_stats_t *out);
const char *elms_link_strerror(int code);

#endif /* ELMS_LINK_H */
