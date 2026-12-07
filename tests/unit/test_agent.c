#include <stdio.h>
#include <stdlib.h>
#include <string.h>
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
    CHECK(elms_config_parse(
        "[agent]\ndevice_id = TEST-PI\nbind = 127.0.0.1\nlisten_port = 5597\nsample_interval_ms = 200\n"
        "[services]\nssh.service = status\n"
        "[security]\nallow_service_actions = no\n", &cfg, err, sizeof(err)) == 0);
    cfg.port = 0;

    elms_agent_t *ag = elms_agent_create(&loop, &cfg);
    CHECK(ag != NULL);
    int port = elms_agent_port(ag);
    CHECK(port > 0);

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

        /* 2. GET_SYSINFO */
        if (elms_link_request(cl, ELMS_MSG_GET_SYSINFO, NULL, 0, resp, sizeof(resp) - 1, &n) != ELMS_LINK_OK)
            _exit(15);
        resp[n] = '\0';
        if (elms_json_parse(resp, n, toks, 128) < 1) _exit(16);

        /* 3. GET_NETWORK */
        if (elms_link_request(cl, ELMS_MSG_GET_NETWORK, NULL, 0, resp, sizeof(resp) - 1, &n) != ELMS_LINK_OK)
            _exit(17);

        /* 4. GET_PROCESSES */
        const char *pq = "{\"limit\":5,\"sort\":\"rss\"}";
        if (elms_link_request(cl, ELMS_MSG_GET_PROCESSES, pq, (uint32_t)strlen(pq),
                              resp, sizeof(resp) - 1, &n) != ELMS_LINK_OK) _exit(18);

        /* 5. GET_SERVICES */
        if (elms_link_request(cl, ELMS_MSG_GET_SERVICES, NULL, 0, resp, sizeof(resp) - 1, &n) != ELMS_LINK_OK)
            _exit(19);
        resp[n] = '\0';
        if (strstr(resp, "ssh.service") == NULL) _exit(20);

        /* 6. Service action disabled + newline injection sanitization */
        const char *act = "{\"service\":\"ssh.service\\nFAKE\",\"action\":\"restart\"}";
        if (elms_link_request(cl, ELMS_MSG_SERVICE_ACTION, act, (uint32_t)strlen(act),
                              resp, sizeof(resp) - 1, &n) != ELMS_LINK_REMOTE) _exit(21);
        resp[n] = '\0';
        nt = elms_json_parse(resp, n, toks, 64);
        if (elms_json_str(resp, toks, elms_json_get(resp, toks, 0, "code"), code, sizeof(code)) != 0 ||
            strcmp(code, "disabled") != 0) _exit(22);

        /* 7. Unknown message type -> ELMS_LINK_REMOTE with code "unknown_type" */
        if (elms_link_request(cl, ELMS_MSG_AUTH, "{}", 2, resp, sizeof(resp) - 1, &n) != ELMS_LINK_REMOTE)
            _exit(23);
        resp[n] = '\0';
        nt = elms_json_parse(resp, n, toks, 64);
        if (elms_json_str(resp, toks, elms_json_get(resp, toks, 0, "code"), code, sizeof(code)) != 0 ||
            strcmp(code, "unknown_type") != 0) _exit(24);

        /* 8. GET_LOGS sees sanitized audit log without raw newline */
        const char *lq = "{\"limit\":10}";
        if (elms_link_request(cl, ELMS_MSG_GET_LOGS, lq, (uint32_t)strlen(lq),
                              resp, sizeof(resp) - 1, &n) != ELMS_LINK_OK) _exit(25);
        resp[n] = '\0';
        if (strstr(resp, "restart ssh.service?FAKE -> disabled") == NULL) _exit(26);

        elms_link_destroy(cl);
        _exit(0);
    }

    int status = 0, reaped = 0;
    for (int i = 0; i < 400; i++) {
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
    elms_loop_close(&loop);
    printf("%d checks, %d failed\n", g_run, g_fail);
    return g_fail != 0;
}
