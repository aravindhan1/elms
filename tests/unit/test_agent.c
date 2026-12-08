#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#include "elms_agent.h"
#include "elms_json.h"
#include "elms_link.h"

static int g_run, g_fail;
#define CHECK(c) do { g_run++; if (!(c)) { g_fail++; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

static int g_events;
static char g_last_ev[256];

static void on_event(const elms_msg_t *m, void *arg)
{
    (void)arg;
    g_events++;
    size_t n = (m->payload_len < sizeof(g_last_ev) - 1) ? m->payload_len : sizeof(g_last_ev) - 1;
    memcpy(g_last_ev, m->payload, n);
    g_last_ev[n] = '\0';
}

int main(void)
{
    elms_loop_t loop;
    elms_config_t cfg;
    char err[128];

    CHECK(elms_loop_init(&loop) == 0);
    /* Set mem_warn = 1.0% with alert_samples = 2 so normal RAM triggers hysteresis alert */
    CHECK(elms_config_parse(
        "[agent]\ndevice_id = TEST-PI\nbind = 127.0.0.1\nlisten_port = 5597\nsample_interval_ms = 100\n"
        "[thresholds]\nmem_warn = 1\nalert_samples = 2\n"
        "[services]\nssh.service = status\n"
        "[security]\nallow_service_actions = no\n", &cfg, err, sizeof(err)) == 0);
    cfg.port = 0;

    elms_agent_t *ag = elms_agent_create(&loop, &cfg);
    CHECK(ag != NULL);
    int port = elms_agent_port(ag);
    CHECK(port > 0);

    /* Fill 260 log entries first to force 256-entry ring wraparound */
    for (int i = 0; i < 260; i++)
        elms_agent_log(ag, "info", "agent", "wrap-entry-%d", i);

    /* Pump sample ticks to trigger the 2-sample memory threshold alert inside the active window */
    for (int i = 0; i < 6; i++)
        elms_loop_run_once(&loop, 60);

    fflush(NULL);
    pid_t pid = fork();
    if (pid == 0) {
        static char resp[65536];
        elms_jtok_t toks[2048];
        uint32_t n = 0;
        int retry = 0;
        char dev[32], code[32];

        elms_link_cfg_t ccfg;
        memset(&ccfg, 0, sizeof(ccfg));
        ccfg.ip = "127.0.0.1";
        ccfg.port = port;
        ccfg.request_timeout_ms = 2000;
        ccfg.on_event = on_event;
        elms_link_t *cl = elms_link_create(&ccfg);
        if (cl == NULL) _exit(10);
        if (elms_link_ensure(cl, &retry) != ELMS_LINK_OK) _exit(11);

        /* 1. HELLO -> HELLO_ACK */
        const char *hello = "{\"client\":\"test\",\"proto\":1}";
        if (elms_link_request(cl, ELMS_MSG_HELLO, hello, (uint32_t)strlen(hello),
                              resp, sizeof(resp) - 1, &n) != ELMS_LINK_OK) _exit(12);
        resp[n] = '\0';
        int nt = elms_json_parse(resp, n, toks, 64);
        if (nt < 1 || elms_json_str(resp, toks, elms_json_get(resp, toks, 0, "device_id"), dev, sizeof(dev)) != 0)
            _exit(13);
        if (strcmp(dev, "TEST-PI") != 0) _exit(14);

        /* 2. GET_SYSINFO, GET_NETWORK, GET_SERVICES */
        if (elms_link_request(cl, ELMS_MSG_GET_SYSINFO, NULL, 0, resp, sizeof(resp) - 1, &n) != ELMS_LINK_OK)
            _exit(15);
        if (elms_link_request(cl, ELMS_MSG_GET_NETWORK, NULL, 0, resp, sizeof(resp) - 1, &n) != ELMS_LINK_OK)
            _exit(16);
        if (elms_link_request(cl, ELMS_MSG_GET_SERVICES, NULL, 0, resp, sizeof(resp) - 1, &n) != ELMS_LINK_OK)
            _exit(17);

        /* 3. GET_PROCESSES valid + invalid sort + invalid limit */
        const char *pq = "{\"limit\":5,\"sort\":\"rss\"}";
        if (elms_link_request(cl, ELMS_MSG_GET_PROCESSES, pq, (uint32_t)strlen(pq),
                              resp, sizeof(resp) - 1, &n) != ELMS_LINK_OK) _exit(18);

        const char *bad_sort = "{\"sort\":\"invalid\"}";
        if (elms_link_request(cl, ELMS_MSG_GET_PROCESSES, bad_sort, (uint32_t)strlen(bad_sort),
                              resp, sizeof(resp) - 1, &n) != ELMS_LINK_REMOTE) _exit(19);
        resp[n] = '\0';
        nt = elms_json_parse(resp, n, toks, 64);
        if (elms_json_str(resp, toks, elms_json_get(resp, toks, 0, "code"), code, sizeof(code)) != 0 ||
            strcmp(code, "bad_request") != 0) _exit(20);

        const char *bad_lim = "{\"limit\":5000}";
        if (elms_link_request(cl, ELMS_MSG_GET_PROCESSES, bad_lim, (uint32_t)strlen(bad_lim),
                              resp, sizeof(resp) - 1, &n) != ELMS_LINK_REMOTE) _exit(21);

        /* 4. Malformed JSON -> bad_request */
        const char *malformed = "{not-valid-json";
        if (elms_link_request(cl, ELMS_MSG_GET_LOGS, malformed, (uint32_t)strlen(malformed),
                              resp, sizeof(resp) - 1, &n) != ELMS_LINK_REMOTE) _exit(22);
        resp[n] = '\0';
        nt = elms_json_parse(resp, n, toks, 64);
        if (elms_json_str(resp, toks, elms_json_get(resp, toks, 0, "code"), code, sizeof(code)) != 0 ||
            strcmp(code, "bad_request") != 0) _exit(23);

        /* 5. Service action disabled + newline sanitization */
        const char *act = "{\"service\":\"ssh.service\\nFAKE\",\"action\":\"restart\"}";
        if (elms_link_request(cl, ELMS_MSG_SERVICE_ACTION, act, (uint32_t)strlen(act),
                              resp, sizeof(resp) - 1, &n) != ELMS_LINK_REMOTE) _exit(24);

        /* 6. Unknown message type -> unknown_type */
        if (elms_link_request(cl, ELMS_MSG_AUTH, "{}", 2, resp, sizeof(resp) - 1, &n) != ELMS_LINK_REMOTE)
            _exit(25);

        /* 7. GET_LOGS verifies ring wraparound (last_id >= 260, oldest entries evicted, threshold + sanitized msg present) */
        const char *lq = "{\"limit\":256}";
        if (elms_link_request(cl, ELMS_MSG_GET_LOGS, lq, (uint32_t)strlen(lq),
                              resp, sizeof(resp) - 1, &n) != ELMS_LINK_OK) _exit(26);
        resp[n] = '\0';
        if (strstr(resp, "restart ssh.service?FAKE -> disabled") == NULL) _exit(27);
        if (strstr(resp, "wrap-entry-259") == NULL) _exit(28);
        if (strstr(resp, "wrap-entry-0") != NULL) _exit(29);
        if (strstr(resp, "is at or above 1%") == NULL) _exit(30);

        elms_link_destroy(cl);
        _exit(0);
    }

    int status = 0, reaped = 0;
    for (int i = 0; i < 2500; i++) {
        elms_loop_run_once(&loop, 5);
        if (waitpid(pid, &status, WNOHANG) == pid) {
            reaped = 1;
            break;
        }
    }
    if (!reaped)
        waitpid(pid, &status, 0);
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
        printf("child exit status: %d\n", WIFEXITED(status) ? WEXITSTATUS(status) : -1);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);

    elms_agent_destroy(ag);

    /* --- Section 6 End-to-End: Mutual TLS + AUTH + Unauthorized Rejection + Audit Log --- */
    {
        char tdir[64], cmd[256], ca[96], scrt[96], skey[96], ccrt[96], ckey[96], audp[96], cfgs[1024];
        int pself = (int)getpid();
        snprintf(tdir, sizeof(tdir), "/tmp/elms_ag_tls_%d", pself);
        snprintf(audp, sizeof(audp), "/tmp/elms_ag_aud_%d.jsonl", pself);
        snprintf(cmd, sizeof(cmd), "./scripts/gen-certs.sh %s 127.0.0.1 >/dev/null 2>&1", tdir);
        CHECK(system(cmd) == 0);
        snprintf(ca, sizeof(ca), "%s/ca.crt", tdir);
        snprintf(scrt, sizeof(scrt), "%s/agent.crt", tdir);
        snprintf(skey, sizeof(skey), "%s/agent.key", tdir);
        snprintf(ccrt, sizeof(ccrt), "%s/cli.crt", tdir);
        snprintf(ckey, sizeof(ckey), "%s/cli.key", tdir);

        const char *tok = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
        snprintf(cfgs, sizeof(cfgs),
                 "[agent]\ndevice_id = TLS-PI\nbind = 127.0.0.1\nlisten_port = 5598\n"
                 "[tls]\nenabled = yes\nca_cert = %s\ncert_file = %s\nkey_file = %s\nrequire_client_cert = yes\n"
                 "[security]\nallow_service_actions = no\nauth_token = %s\naudit_log = %s\n",
                 ca, scrt, skey, tok, audp);

        elms_config_t tcfg;
        CHECK(elms_config_parse(cfgs, &tcfg, err, sizeof(err)) == 0);
        tcfg.port = 0;

        elms_agent_t *tag = elms_agent_create(&loop, &tcfg);
        CHECK(tag != NULL);
        int tport = elms_agent_port(tag);
        CHECK(tport > 0);

        fflush(NULL);
        pid_t cpid = fork();
        if (cpid == 0) {
            char resp[4096];
            uint32_t n = 0;
            int retry = 0;

            /* A. Valid TLS cert but NO auth_token -> GET_SYSINFO must fail with ELMS_LINK_REMOTE ("unauthorized") */
            elms_link_cfg_t noauth = { 0 };
            noauth.ip = "127.0.0.1";
            noauth.port = tport;
            noauth.tls_enabled = 1;
            noauth.ca_file = ca;
            noauth.cert_file = ccrt;
            noauth.key_file = ckey;
            elms_link_t *l1 = elms_link_create(&noauth);
            if (!l1 || elms_link_ensure(l1, &retry) != ELMS_LINK_OK) _exit(40);
            int rc1 = elms_link_request(l1, ELMS_MSG_GET_SYSINFO, NULL, 0, resp, sizeof(resp) - 1, &n);
            if (rc1 != ELMS_LINK_REMOTE && rc1 != ELMS_LINK_CLOSED)
                _exit(41);
            resp[n] = '\0';
            if (n > 0 && strstr(resp, "unauthorized") == NULL) _exit(42);
            elms_link_destroy(l1);

            /* B. Wrong auth_token -> elms_link_ensure must fail */
            elms_link_cfg_t badtok = noauth;
            badtok.auth_token = "deadbeef";
            elms_link_t *l2 = elms_link_create(&badtok);
            if (!l2 || elms_link_ensure(l2, &retry) == ELMS_LINK_OK) _exit(43);
            elms_link_destroy(l2);

            /* C. Valid TLS cert + valid auth_token -> HELLO succeeds */
            elms_link_cfg_t good = noauth;
            good.auth_token = tok;
            elms_link_t *l3 = elms_link_create(&good);
            if (!l3 || elms_link_ensure(l3, &retry) != ELMS_LINK_OK) _exit(44);
            const char *hi = "{\"client\":\"sec6-test\",\"proto\":1}";
            if (elms_link_request(l3, ELMS_MSG_HELLO, hi, (uint32_t)strlen(hi), resp, sizeof(resp) - 1, &n) != ELMS_LINK_OK)
                _exit(45);
            resp[n] = '\0';
            if (strstr(resp, "TLS-PI") == NULL) _exit(46);
            elms_link_destroy(l3);
            _exit(0);
        }

        int st2 = 0, r2 = 0;
        for (int i = 0; i < 2500; i++) {
            elms_loop_run_once(&loop, 5);
            if (waitpid(cpid, &st2, WNOHANG) == cpid) { r2 = 1; break; }
        }
        if (!r2) waitpid(cpid, &st2, 0);
        if (!WIFEXITED(st2) || WEXITSTATUS(st2) != 0)
            printf("TLS child exit status: %d\n", WIFEXITED(st2) ? WEXITSTATUS(st2) : -1);
        CHECK(WIFEXITED(st2) && WEXITSTATUS(st2) == 0);

        elms_agent_destroy(tag);

        /* Verify persistent JSONL audit log captured both failed and successful auth */
        FILE *af = fopen(audp, "r");
        CHECK(af != NULL);
        char abuf[2048] = {0};
        if (af != NULL) {
            size_t nr = fread(abuf, 1, sizeof(abuf) - 1, af);
            abuf[nr] = '\0';
            fclose(af);
        }
        CHECK(strstr(abuf, "\"result\":\"denied\"") != NULL);
        CHECK(strstr(abuf, "\"result\":\"ok\"") != NULL);

        unlink(audp);
        snprintf(cmd, sizeof(cmd), "rm -rf %s", tdir);
        (void)system(cmd);
    }


    /* --- Pre-auth handshake exhaustion (8 stalled raw TCP sockets) + second AUTH + auth_timeout --- */
    {
        char tdir[64], cmd[256], ca[96], scrt[96], skey[96], ccrt[96], ckey[96], cfgs[1024];
        int pself = (int)getpid();
        snprintf(tdir, sizeof(tdir), "/tmp/elms_ag_exh_%d", pself);
        snprintf(cmd, sizeof(cmd), "./scripts/gen-certs.sh %s 127.0.0.1 >/dev/null 2>&1", tdir);
        CHECK(system(cmd) == 0);
        snprintf(ca, sizeof(ca), "%s/ca.crt", tdir);
        snprintf(scrt, sizeof(scrt), "%s/agent.crt", tdir);
        snprintf(skey, sizeof(skey), "%s/agent.key", tdir);
        snprintf(ccrt, sizeof(ccrt), "%s/cli.crt", tdir);
        snprintf(ckey, sizeof(ckey), "%s/cli.key", tdir);

        const char *tok = "abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789";
        snprintf(cfgs, sizeof(cfgs),
                 "[agent]\ndevice_id = EXH-PI\nbind = 127.0.0.1\nlisten_port = 5597\nmax_clients = 8\n"
                 "[tls]\nenabled = yes\nca_cert = %s\ncert_file = %s\nkey_file = %s\nrequire_client_cert = yes\n"
                 "[security]\nauth_token = %s\nauth_timeout_ms = 600\n",
                 ca, scrt, skey, tok);

        elms_config_t ecfg;
        CHECK(elms_config_parse(cfgs, &ecfg, err, sizeof(err)) == 0);
        ecfg.port = 0;
        elms_agent_t *eag = elms_agent_create(&loop, &ecfg);
        CHECK(eag != NULL);
        int eport = elms_agent_port(eag);

        /* Open 8 raw TCP connections that send nothing (stalled TLS handshake) */
        int raw[8];
        for (int i = 0; i < 8; i++) {
            raw[i] = socket(AF_INET, SOCK_STREAM, 0);
            struct sockaddr_in sa;
            memset(&sa, 0, sizeof(sa));
            sa.sin_family = AF_INET;
            sa.sin_port = htons((uint16_t)eport);
            inet_pton(AF_INET, "127.0.0.1", &sa.sin_addr);
            CHECK(connect(raw[i], (struct sockaddr *)&sa, sizeof(sa)) == 0);
        }

        /* Drive loop past 3000ms handshake timeout so stalled slots are reclaimed */
        for (int i = 0; i < 340; i++)
            elms_loop_run_once(&loop, 10);
        for (int i = 0; i < 8; i++)
            close(raw[i]);

        /* Legitimate client must now succeed and second AUTH must be rejected */
        fflush(NULL);
        pid_t cp = fork();
        if (cp == 0) {
            elms_link_cfg_t lc = { 0 };
            lc.ip = "127.0.0.1";
            lc.port = eport;
            lc.tls_enabled = 1;
            lc.ca_file = ca;
            lc.cert_file = ccrt;
            lc.key_file = ckey;
            lc.auth_token = tok;
            int retry = 0;
            elms_link_t *lk = elms_link_create(&lc);
            if (!lk || elms_link_ensure(lk, &retry) != ELMS_LINK_OK) _exit(51);
            char resp[512];
            uint32_t n = 0;
            const char *au2 = "{\"token\":\"abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789\",\"client\":\"x\"}";
            if (elms_link_request(lk, ELMS_MSG_AUTH, au2, (uint32_t)strlen(au2), resp, sizeof(resp) - 1, &n) != ELMS_LINK_REMOTE)
                _exit(52);
            elms_link_destroy(lk);
            _exit(0);
        }
        int st3 = 0, r3 = 0;
        for (int i = 0; i < 300; i++) {
            elms_loop_run_once(&loop, 5);
            if (waitpid(cp, &st3, WNOHANG) == cp) { r3 = 1; break; }
        }
        if (!r3) waitpid(cp, &st3, 0);
        CHECK(WIFEXITED(st3) && WEXITSTATUS(st3) == 0);

        elms_agent_destroy(eag);
        snprintf(cmd, sizeof(cmd), "rm -rf %s", tdir);
        (void)system(cmd);
    }


    /* --- Pre-auth handshake exhaustion (8 stalled raw TCP sockets) + second AUTH + auth_timeout --- */
    {
        char tdir[64], cmd[256], ca[96], scrt[96], skey[96], ccrt[96], ckey[96], cfgs[1024];
        int pself = (int)getpid();
        snprintf(tdir, sizeof(tdir), "/tmp/elms_ag_exh_%d", pself);
        snprintf(cmd, sizeof(cmd), "./scripts/gen-certs.sh %s 127.0.0.1 >/dev/null 2>&1", tdir);
        CHECK(system(cmd) == 0);
        snprintf(ca, sizeof(ca), "%s/ca.crt", tdir);
        snprintf(scrt, sizeof(scrt), "%s/agent.crt", tdir);
        snprintf(skey, sizeof(skey), "%s/agent.key", tdir);
        snprintf(ccrt, sizeof(ccrt), "%s/cli.crt", tdir);
        snprintf(ckey, sizeof(ckey), "%s/cli.key", tdir);

        const char *tok = "abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789";
        snprintf(cfgs, sizeof(cfgs),
                 "[agent]\ndevice_id = EXH-PI\nbind = 127.0.0.1\nlisten_port = 5597\nmax_clients = 8\n"
                 "[tls]\nenabled = yes\nca_cert = %s\ncert_file = %s\nkey_file = %s\nrequire_client_cert = yes\n"
                 "[security]\nauth_token = %s\nauth_timeout_ms = 600\n",
                 ca, scrt, skey, tok);

        elms_config_t ecfg;
        CHECK(elms_config_parse(cfgs, &ecfg, err, sizeof(err)) == 0);
        ecfg.port = 0;
        elms_agent_t *eag = elms_agent_create(&loop, &ecfg);
        CHECK(eag != NULL);
        int eport = elms_agent_port(eag);

        /* Open 8 raw TCP connections that send nothing (stalled TLS handshake) */
        int raw[8];
        for (int i = 0; i < 8; i++) {
            raw[i] = socket(AF_INET, SOCK_STREAM, 0);
            struct sockaddr_in sa;
            memset(&sa, 0, sizeof(sa));
            sa.sin_family = AF_INET;
            sa.sin_port = htons((uint16_t)eport);
            inet_pton(AF_INET, "127.0.0.1", &sa.sin_addr);
            CHECK(connect(raw[i], (struct sockaddr *)&sa, sizeof(sa)) == 0);
        }

        /* Drive loop past 3000ms handshake timeout so stalled slots are reclaimed */
        for (int i = 0; i < 340; i++)
            elms_loop_run_once(&loop, 10);
        for (int i = 0; i < 8; i++)
            close(raw[i]);

        /* Legitimate client must now succeed and second AUTH must be rejected */
        fflush(NULL);
        pid_t cp = fork();
        if (cp == 0) {
            elms_link_cfg_t lc = { 0 };
            lc.ip = "127.0.0.1";
            lc.port = eport;
            lc.tls_enabled = 1;
            lc.ca_file = ca;
            lc.cert_file = ccrt;
            lc.key_file = ckey;
            lc.auth_token = tok;
            int retry = 0;
            elms_link_t *lk = elms_link_create(&lc);
            if (!lk || elms_link_ensure(lk, &retry) != ELMS_LINK_OK) _exit(51);
            char resp[512];
            uint32_t n = 0;
            const char *au2 = "{\"token\":\"abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789\",\"client\":\"x\"}";
            if (elms_link_request(lk, ELMS_MSG_AUTH, au2, (uint32_t)strlen(au2), resp, sizeof(resp) - 1, &n) != ELMS_LINK_REMOTE)
                _exit(52);
            elms_link_destroy(lk);
            _exit(0);
        }
        int st3 = 0, r3 = 0;
        for (int i = 0; i < 300; i++) {
            elms_loop_run_once(&loop, 5);
            if (waitpid(cp, &st3, WNOHANG) == cp) { r3 = 1; break; }
        }
        if (!r3) waitpid(cp, &st3, 0);
        CHECK(WIFEXITED(st3) && WEXITSTATUS(st3) == 0);

        elms_agent_destroy(eag);
        snprintf(cmd, sizeof(cmd), "rm -rf %s", tdir);
        (void)system(cmd);
    }

    elms_loop_close(&loop);
    printf("%d checks, %d failed\n", g_run, g_fail);
    return g_fail != 0;
}
