#include "elms_tls.h"

#include <openssl/err.h>
#include <openssl/ssl.h>
#include <openssl/pem.h>
#include <openssl/x509.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct elms_tls_ctx {
    SSL_CTX *ctx;
    int      is_server;
};

struct elms_tls_conn {
    SSL *ssl;
    int  hs_done;
};

elms_tls_ctx_t *elms_tls_ctx_create(const elms_tls_cfg_t *cfg)
{
    if (cfg == NULL || cfg->cert_file == NULL || cfg->key_file == NULL)
        return NULL;
    if (cfg->verify_peer && cfg->ca_file == NULL)
        return NULL;

    const SSL_METHOD *meth = cfg->is_server ? TLS_server_method() : TLS_client_method();
    SSL_CTX *ctx = SSL_CTX_new(meth);
    if (ctx == NULL)
        return NULL;

    SSL_CTX_set_min_proto_version(ctx, TLS1_3_VERSION);
    SSL_CTX_set_max_proto_version(ctx, TLS1_3_VERSION);
    SSL_CTX_set_options(ctx, SSL_OP_NO_COMPRESSION | SSL_OP_NO_RENEGOTIATION);

    if (SSL_CTX_use_certificate_chain_file(ctx, cfg->cert_file) != 1 ||
        SSL_CTX_use_PrivateKey_file(ctx, cfg->key_file, SSL_FILETYPE_PEM) != 1 ||
        SSL_CTX_check_private_key(ctx) != 1) {
        SSL_CTX_free(ctx);
        return NULL;
    }

    if (cfg->ca_file != NULL && SSL_CTX_load_verify_locations(ctx, cfg->ca_file, NULL) != 1) {
        SSL_CTX_free(ctx);
        return NULL;
    }

    if (cfg->verify_peer) {
        int mode = SSL_VERIFY_PEER | (cfg->is_server ? SSL_VERIFY_FAIL_IF_NO_PEER_CERT : 0);
        SSL_CTX_set_verify(ctx, mode, NULL);
        SSL_CTX_set_verify_depth(ctx, 2);
    } else {
        SSL_CTX_set_verify(ctx, SSL_VERIFY_NONE, NULL);
    }

    elms_tls_ctx_t *wrap = calloc(1, sizeof(*wrap));
    if (wrap == NULL) {
        SSL_CTX_free(ctx);
        return NULL;
    }
    wrap->ctx = ctx;
    wrap->is_server = cfg->is_server;
    return wrap;
}

void elms_tls_ctx_destroy(elms_tls_ctx_t *ctx)
{
    if (ctx == NULL)
        return;
    if (ctx->ctx != NULL)
        SSL_CTX_free(ctx->ctx);
    free(ctx);
}

elms_tls_conn_t *elms_tls_attach(elms_tls_ctx_t *ctx, int fd)
{
    if (ctx == NULL || fd < 0)
        return NULL;

    SSL *ssl = SSL_new(ctx->ctx);
    if (ssl == NULL)
        return NULL;
    if (SSL_set_fd(ssl, fd) != 1) {
        SSL_free(ssl);
        return NULL;
    }
    if (ctx->is_server)
        SSL_set_accept_state(ssl);
    else
        SSL_set_connect_state(ssl);

    elms_tls_conn_t *tc = calloc(1, sizeof(*tc));
    if (tc == NULL) {
        SSL_free(ssl);
        return NULL;
    }
    tc->ssl = ssl;
    return tc;
}

void elms_tls_free(elms_tls_conn_t *tc)
{
    if (tc == NULL)
        return;
    if (tc->ssl != NULL) {
        SSL_shutdown(tc->ssl);
        SSL_free(tc->ssl);
    }
    free(tc);
}

int elms_tls_handshake(elms_tls_conn_t *tc)
{
    if (tc == NULL)
        return ELMS_TLS_ERR;
    if (tc->hs_done)
        return ELMS_TLS_OK;

    int r = SSL_do_handshake(tc->ssl);
    if (r == 1) {
        tc->hs_done = 1;
        return ELMS_TLS_OK;
    }
    int err = SSL_get_error(tc->ssl, r);
    if (err == SSL_ERROR_WANT_READ || err == SSL_ERROR_WANT_WRITE)
        return ELMS_TLS_WANT_IO;
    return ELMS_TLS_ERR;
}

int elms_tls_handshake_done(const elms_tls_conn_t *tc)
{
    return tc != NULL && tc->hs_done;
}

ssize_t elms_tls_read(elms_tls_conn_t *tc, void *buf, size_t len, int *want_io)
{
    if (want_io != NULL)
        *want_io = 0;
    if (tc == NULL || buf == NULL || len == 0)
        return -1;

    int r = SSL_read(tc->ssl, buf, (int)len);
    if (r > 0)
        return (ssize_t)r;

    int err = SSL_get_error(tc->ssl, r);
    if (err == SSL_ERROR_ZERO_RETURN)
        return 0;
    if (err == SSL_ERROR_WANT_READ || err == SSL_ERROR_WANT_WRITE) {
        if (want_io != NULL)
            *want_io = 1;
        return -1;
    }
    return -1;
}

ssize_t elms_tls_write(elms_tls_conn_t *tc, const void *buf, size_t len, int *want_io)
{
    if (want_io != NULL)
        *want_io = 0;
    if (tc == NULL || buf == NULL || len == 0)
        return -1;

    int r = SSL_write(tc->ssl, buf, (int)len);
    if (r > 0)
        return (ssize_t)r;

    int err = SSL_get_error(tc->ssl, r);
    if (err == SSL_ERROR_WANT_READ || err == SSL_ERROR_WANT_WRITE) {
        if (want_io != NULL)
            *want_io = 1;
        return -1;
    }
    return -1;
}

int elms_tls_peer_cn(const elms_tls_conn_t *tc, char *out, size_t cap)
{
    if (tc == NULL || out == NULL || cap == 0)
        return -1;
    out[0] = '\0';

    X509 *cert = SSL_get_peer_certificate(tc->ssl);
    if (cert == NULL)
        return -1;

    X509_NAME *subj = X509_get_subject_name(cert);
    int len = X509_NAME_get_text_by_NID(subj, NID_commonName, out, (int)cap);
    X509_free(cert);
    return (len > 0) ? 0 : -1;
}

int elms_days_left(time_t not_after, time_t now)
{
    if (not_after <= now)
        return 0;
    return (int)((not_after - now) / 86400);
}

int elms_tls_cert_days_left(const char *cert_path, time_t now)
{
    if (cert_path == NULL || cert_path[0] == '\0')
        return -1;
    FILE *fp = fopen(cert_path, "r");
    if (fp == NULL)
        return -1;
    X509 *cert = PEM_read_X509(fp, NULL, NULL, NULL);
    fclose(fp);
    if (cert == NULL)
        return -1;

    const ASN1_TIME *na = X509_get0_notAfter(cert);
    struct tm tm_na;
    memset(&tm_na, 0, sizeof(tm_na));
    int rc = -1;
    if (na != NULL && ASN1_TIME_to_tm(na, &tm_na) == 1) {
        time_t exp_t = timegm(&tm_na);
        rc = elms_days_left(exp_t, now);
    }
    X509_free(cert);
    return rc;
}
