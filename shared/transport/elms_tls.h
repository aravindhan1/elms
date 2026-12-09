#ifndef ELMS_TLS_H
#define ELMS_TLS_H

#include <stddef.h>
#include <sys/types.h>

typedef struct elms_tls_ctx elms_tls_ctx_t;
typedef struct elms_tls_conn elms_tls_conn_t;

typedef struct {
    int         is_server;
    const char *ca_file;
    const char *cert_file;
    const char *key_file;
    int         verify_peer;
} elms_tls_cfg_t;

#define ELMS_TLS_OK        0
#define ELMS_TLS_WANT_IO   1
#define ELMS_TLS_CLOSED    2
#define ELMS_TLS_ERR     (-1)

elms_tls_ctx_t  *elms_tls_ctx_create(const elms_tls_cfg_t *cfg);
void             elms_tls_ctx_destroy(elms_tls_ctx_t *ctx);
elms_tls_conn_t *elms_tls_attach(elms_tls_ctx_t *ctx, int fd);
void             elms_tls_free(elms_tls_conn_t *tc);
int              elms_tls_handshake(elms_tls_conn_t *tc);
int              elms_tls_handshake_done(const elms_tls_conn_t *tc);
ssize_t          elms_tls_read(elms_tls_conn_t *tc, void *buf, size_t len, int *want_io);
ssize_t          elms_tls_write(elms_tls_conn_t *tc, const void *buf, size_t len, int *want_io);
int              elms_tls_peer_cn(const elms_tls_conn_t *tc, char *out, size_t cap);

#include <time.h>
int              elms_days_left(time_t not_after, time_t now);
int              elms_tls_cert_days_left(const char *cert_path, time_t now);

#endif
