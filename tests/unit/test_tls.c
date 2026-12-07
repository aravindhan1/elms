#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include "elms_tls.h"

static int g_run, g_fail;
#define CHECK(c) do { g_run++; if (!(c)) { g_fail++; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

static int drive_hs(elms_tls_conn_t *s, elms_tls_conn_t *c)
{
    int sr = ELMS_TLS_WANT_IO, cr = ELMS_TLS_WANT_IO;
    for (int i = 0; i < 60; i++) {
        if (sr == ELMS_TLS_WANT_IO) sr = elms_tls_handshake(s);
        if (cr == ELMS_TLS_WANT_IO) cr = elms_tls_handshake(c);
        if (sr == ELMS_TLS_ERR || cr == ELMS_TLS_ERR)
            return -1;
        if (sr == ELMS_TLS_OK && cr == ELMS_TLS_OK)
            return 0;
    }
    return -1;
}

int main(void)
{
    char dir[64], dir2[64], cmd[256], ca[96], ca2[96], scrt[96], skey[96], ccrt[96], ckey[96], cn[64];
    int pid = (int)getpid();
    snprintf(dir, sizeof(dir), "/tmp/elms_tls_%d", pid);
    snprintf(dir2, sizeof(dir2), "/tmp/elms_tls2_%d", pid);
    snprintf(cmd, sizeof(cmd), "./scripts/gen-certs.sh %s 127.0.0.1 >/dev/null 2>&1", dir);
    CHECK(system(cmd) == 0);
    snprintf(cmd, sizeof(cmd), "./scripts/gen-certs.sh %s 127.0.0.1 >/dev/null 2>&1", dir2);
    CHECK(system(cmd) == 0);

    snprintf(ca, sizeof(ca), "%s/ca.crt", dir);
    snprintf(ca2, sizeof(ca2), "%s/ca.crt", dir2);
    snprintf(scrt, sizeof(scrt), "%s/agent.crt", dir);
    snprintf(skey, sizeof(skey), "%s/agent.key", dir);
    snprintf(ccrt, sizeof(ccrt), "%s/cli.crt", dir);
    snprintf(ckey, sizeof(ckey), "%s/cli.key", dir);

    elms_tls_cfg_t scfg = { 1, ca, scrt, skey, 1 };
    elms_tls_cfg_t ccfg = { 0, ca, ccrt, ckey, 1 };
    elms_tls_ctx_t *sctx = elms_tls_ctx_create(&scfg);
    elms_tls_ctx_t *cctx = elms_tls_ctx_create(&ccfg);
    CHECK(sctx != NULL && cctx != NULL);

    /* 1. Valid mutual TLS 1.3 */
    int sv[2];
    CHECK(socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0, sv) == 0);
    elms_tls_conn_t *st = elms_tls_attach(sctx, sv[0]);
    elms_tls_conn_t *ct = elms_tls_attach(cctx, sv[1]);
    CHECK(drive_hs(st, ct) == 0);
    CHECK(elms_tls_peer_cn(st, cn, sizeof(cn)) == 0 && strcmp(cn, "elms-cli") == 0);
    int wio = 0;
    CHECK(elms_tls_write(ct, "hello-tls", 9, &wio) == 9);
    char buf[32] = {0};
    CHECK(elms_tls_read(st, buf, sizeof(buf), &wio) == 9 && strcmp(buf, "hello-tls") == 0);
    elms_tls_free(ct); elms_tls_free(st); close(sv[0]); close(sv[1]);

    /* 2. Wrong CA rejected */
    elms_tls_cfg_t bad_ca_cfg = { 0, ca2, ccrt, ckey, 1 };
    elms_tls_ctx_t *bad_ca_ctx = elms_tls_ctx_create(&bad_ca_cfg);
    CHECK(socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0, sv) == 0);
    st = elms_tls_attach(sctx, sv[0]);
    ct = elms_tls_attach(bad_ca_ctx, sv[1]);
    CHECK(drive_hs(st, ct) != 0);
    elms_tls_free(ct); elms_tls_free(st); close(sv[0]); close(sv[1]);
    elms_tls_ctx_destroy(bad_ca_ctx);

    /* 3. Plaintext client rejected by TLS server */
    CHECK(socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0, sv) == 0);
    st = elms_tls_attach(sctx, sv[0]);
    CHECK(write(sv[1], "GET / HTTP/1.1\r\n\r\n", 18) == 18);
    CHECK(elms_tls_handshake(st) == ELMS_TLS_ERR);
    elms_tls_free(st); close(sv[0]); close(sv[1]);

    elms_tls_ctx_destroy(cctx);
    elms_tls_ctx_destroy(sctx);
    snprintf(cmd, sizeof(cmd), "rm -rf %s %s", dir, dir2);
    (void)system(cmd);
    printf("%d checks, %d failed\n", g_run, g_fail);
    return g_fail != 0;
}
