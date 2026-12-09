#ifndef ELMS_SERVER_H
#define ELMS_SERVER_H

#include <stddef.h>
#include <stdint.h>

#include "elms_conn.h"
#include "elms_loop.h"
#include "elms_proto.h"

typedef struct elms_server elms_server_t;
typedef struct elms_client elms_client_t;

typedef enum {
    ELMS_CLOSE_PEER = 1,        /* the client went away */
    ELMS_CLOSE_PROTOCOL,        /* it sent something invalid */
    ELMS_CLOSE_IDLE,            /* it sent nothing for too long */
    ELMS_CLOSE_SLOW,            /* it does not read our replies */
    ELMS_CLOSE_IO,              /* socket or loop error */
    ELMS_CLOSE_SERVER           /* we closed it on purpose */
} elms_close_reason_t;

typedef struct {
    const char *bind_ip;                /* NULL = all interfaces */
    int         port;                   /* 0 = pick a free port */
    int         max_clients;            /* 0 = 8 */
    size_t      max_request_payload;    /* 0 = 4096 */
    size_t      out_cap;                /* 0 = about 512 KB */
    int         idle_timeout_ms;        /* 0 = never */
    int         handshake_timeout_ms;   /* 0 = 3000 for TLS handshake */
    int         sweep_ms;               /* 0 = 1000: how often to check */
    elms_tls_ctx_t *tls_ctx;            /* optional TLS context */
    void (*on_connect)(elms_client_t *c, void *arg);                    /* optional */
    void (*on_message)(elms_client_t *c, const elms_msg_t *msg, void *arg);
    void (*on_close)(elms_client_t *c, elms_close_reason_t why, void *arg); /* optional */
    void *arg;
} elms_server_cfg_t;

elms_server_t *elms_server_create(elms_loop_t *loop, const elms_server_cfg_t *cfg);
void elms_server_destroy(elms_server_t *s);
int  elms_server_port(const elms_server_t *s);
int  elms_server_client_count(const elms_server_t *s);
void elms_server_for_each_client(elms_server_t *s, void (*fn)(elms_client_t *c, void *arg), void *arg);

/* Send a frame to every connected client. Returns how many accepted it. */
int elms_server_broadcast(elms_server_t *s, uint8_t type, uint8_t flags,
                          uint32_t request_id, const void *payload, uint32_t len);

/* ELMS_CONN_OK, ELMS_CONN_FULL (the client is then closed as SLOW) or
 * ELMS_CONN_ERR. msg->payload in on_message is valid only during the callback. */
int  elms_client_send(elms_client_t *c, uint8_t type, uint8_t flags,
                      uint32_t request_id, const void *payload, uint32_t len);

/* Safe inside callbacks: the actual close happens afterwards. */
void elms_client_close(elms_client_t *c);

const char *elms_client_peer(const elms_client_t *c);           /* "ip:port" */
int  elms_client_peer_cn(const elms_client_t *c, char *out, size_t cap);
void  elms_client_set_user(elms_client_t *c, void *user);
void *elms_client_user(const elms_client_t *c);

const char *elms_close_reason_str(elms_close_reason_t why);

#endif /* ELMS_SERVER_H */
