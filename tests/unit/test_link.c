#define _GNU_SOURCE

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#include "elms_link.h"
#include "elms_server.h"

static int g_run, g_fail;

#define CHECK(cond) \
    do { \
        g_run++; \
        if (!(cond)) { \
            g_fail++; \
            printf("FAIL line %d: %s\n", __LINE__, #cond); \
        } \
    } while (0)

/* ---------- the test server (runs in a child process) ---------- */

static void srv_on_message(elms_client_t *c, const elms_msg_t *m, void *arg)
{
    static uint8_t big[3000];
    (void)arg;

    switch (m->type) {
    case ELMS_MSG_GET_SYSINFO:                  /* plain echo */
        elms_client_send(c, m->type, ELMS_FLAG_RESPONSE, m->request_id,
                         m->payload, m->payload_len);
        break;
    case ELMS_MSG_GET_PROCESSES:                /* an EVENT first, then the reply */
        elms_client_send(c, ELMS_MSG_EVENT, 0, 0, "ev1", 3);
        elms_client_send(c, m->type, ELMS_FLAG_RESPONSE, m->request_id, "done", 4);
        break;
    case ELMS_MSG_GET_NETWORK:                  /* a stale reply first */
        elms_client_send(c, m->type, ELMS_FLAG_RESPONSE, m->request_id + 1000,
                         "old", 3);
        elms_client_send(c, m->type, ELMS_FLAG_RESPONSE, m->request_id, "fresh", 5);
        break;
    case ELMS_MSG_SERVICE_ACTION:               /* a refusal */
        elms_client_send(c, ELMS_MSG_ERROR, ELMS_FLAG_RESPONSE, m->request_id,
                         "denied", 6);
        break;
    case ELMS_MSG_GET_LOGS:                     /* a big answer */
        memset(big, 'L', sizeof(big));
        elms_client_send(c, m->type, ELMS_FLAG_RESPONSE, m->request_id,
                         big, sizeof(big));
        break;
    case ELMS_MSG_GET_SERVICES:                 /* never answers */
        break;
    case ELMS_MSG_HELLO:                        /* hangs up */
        elms_client_close(c);
        break;
    default:
        break;
    }
}

static int free_port(void)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in a;
    socklen_t len = sizeof(a);

    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (fd < 0 || bind(fd, (struct sockaddr *)&a, sizeof(a)) != 0 ||
        getsockname(fd, (struct sockaddr *)&a, &len) != 0)
        exit(2);
    int port = ntohs(a.sin_port);
    close(fd);
    return port;
}

static pid_t start_server(int port)
{
    int ready[2];

    fflush(NULL);
    if (pipe(ready) != 0)
        exit(2);

    pid_t pid = fork();
    if (pid < 0)
        exit(2);

    if (pid == 0) {
        close(ready[0]);

        elms_loop_t loop;
        elms_server_cfg_t cfg;
        memset(&cfg, 0, sizeof(cfg));
        cfg.bind_ip = "127.0.0.1";
        cfg.port = port;
        cfg.max_clients = 4;
        cfg.on_message = srv_on_message;

        if (elms_loop_init(&loop) != 0)
            _exit(3);
        elms_server_t *s = elms_server_create(&loop, &cfg);
        if (s == NULL)
            _exit(4);

        char ok = 1;
        if (write(ready[1], &ok, 1) != 1)
            _exit(5);
        close(ready[1]);

        elms_loop_run(&loop);                   /* until the parent kills us */
        _exit(0);
    }

    close(ready[1]);
    char ok = 0;
    if (read(ready[0], &ok, 1) != 1 || !ok) {
        printf("test server failed to start\n");
        exit(2);
    }
    close(ready[0]);
    return pid;
}

static void stop_server(pid_t pid)
{
    kill(pid, SIGKILL);
    waitpid(pid, NULL, 0);
}

/* ---------- helpers ---------- */

static int g_events;
static char g_evbuf[16];

static void on_event(const elms_msg_t *m, void *arg)
{
    (void)arg;
    g_events++;
    size_t n = (m->payload_len < sizeof(g_evbuf) - 1) ? m->payload_len
                                                      : sizeof(g_evbuf) - 1;
    memcpy(g_evbuf, m->payload, n);
    g_evbuf[n] = '\0';
}

static elms_link_t *make_link(int port, int keepalive, int dead,
                              int req_timeout, int base, int max)
{
    elms_link_cfg_t cfg;

    memset(&cfg, 0, sizeof(cfg));
    cfg.ip = "127.0.0.1";
    cfg.port = port;
    cfg.connect_timeout_ms = 500;
    cfg.request_timeout_ms = req_timeout;
    cfg.keepalive_ms = keepalive;
    cfg.dead_ms = dead;
    cfg.backoff_base_ms = base;
    cfg.backoff_max_ms = max;
    cfg.on_event = on_event;

    elms_link_t *l = elms_link_create(&cfg);
    if (l == NULL)
        exit(2);
    return l;
}

static int req(elms_link_t *l, uint8_t type, const void *p, uint32_t len,
               void *out, size_t cap, uint32_t *n)
{
    return elms_link_request(l, type, p, len, out, cap, n);
}

/* ---------- tests ---------- */

static void test_requests(void)
{
    int port = free_port();
    pid_t srv = start_server(port);
    elms_link_t *l = make_link(port, 10000, 30000, 1000, 20, 80);
    uint8_t buf[100];
    static uint8_t bigbuf[4096], huge[5000];
    uint32_t n = 0;
    int retry = 0;
    elms_link_stats_t st;

    CHECK(elms_link_ensure(l, &retry) == ELMS_LINK_OK);
    CHECK(elms_link_connected(l));

    CHECK(req(l, ELMS_MSG_GET_SYSINFO, "abc", 3, buf, sizeof(buf), &n) == ELMS_LINK_OK);
    CHECK(n == 3 && memcmp(buf, "abc", 3) == 0);

    CHECK(req(l, ELMS_MSG_GET_SYSINFO, NULL, 0, buf, sizeof(buf), &n) == ELMS_LINK_OK);
    CHECK(n == 0);

    g_events = 0;                               /* an event between request and reply */
    long long t0 = elms_now_ms();
    CHECK(req(l, ELMS_MSG_GET_PROCESSES, NULL, 0, buf, sizeof(buf), &n) == ELMS_LINK_OK);
    printf("event+reply request took %lld ms\n", elms_now_ms() - t0);
    CHECK(n == 4 && memcmp(buf, "done", 4) == 0);
    CHECK(g_events == 1 && strcmp(g_evbuf, "ev1") == 0);

    CHECK(req(l, ELMS_MSG_GET_NETWORK, NULL, 0, buf, sizeof(buf), &n) == ELMS_LINK_OK);
    CHECK(n == 5 && memcmp(buf, "fresh", 5) == 0);
    elms_link_stats(l, &st);
    CHECK(st.stale_replies == 1);

    CHECK(req(l, ELMS_MSG_SERVICE_ACTION, "restart nginx", 13, buf, sizeof(buf), &n)
          == ELMS_LINK_REMOTE);
    CHECK(n == 6 && memcmp(buf, "denied", 6) == 0);

    CHECK(req(l, ELMS_MSG_GET_LOGS, NULL, 0, buf, 100, &n) == ELMS_LINK_TOOBIG);
    CHECK(req(l, ELMS_MSG_GET_SYSINFO, "ok", 2, buf, sizeof(buf), &n) == ELMS_LINK_OK);
    CHECK(n == 2);                              /* the link survived TOOBIG */

    CHECK(req(l, ELMS_MSG_GET_LOGS, NULL, 0, bigbuf, sizeof(bigbuf), &n) == ELMS_LINK_OK);
    CHECK(n == 3000);

    CHECK(req(l, ELMS_MSG_GET_SYSINFO, huge, sizeof(huge), buf, sizeof(buf), &n)
          == ELMS_LINK_ERR);                    /* refused locally, no disconnect */
    CHECK(elms_link_connected(l));

    elms_link_destroy(l);
    stop_server(srv);
}

static void test_timeout(void)
{
    int port = free_port();
    pid_t srv = start_server(port);
    elms_link_t *l = make_link(port, 10000, 30000, 200, 20, 80);
    uint8_t buf[16];
    uint32_t n;
    int retry;

    CHECK(elms_link_ensure(l, &retry) == ELMS_LINK_OK);

    long long t0 = elms_now_ms();
    CHECK(req(l, ELMS_MSG_GET_SERVICES, NULL, 0, buf, sizeof(buf), &n) == ELMS_LINK_TIMEOUT);
    long long dt = elms_now_ms() - t0;
    printf("request timeout fired after %lld ms (limit 200)\n", dt);
    CHECK(dt >= 190 && dt < 400);

    CHECK(elms_link_connected(l));              /* a timeout does not kill the link */
    CHECK(req(l, ELMS_MSG_GET_SYSINFO, "x", 1, buf, sizeof(buf), &n) == ELMS_LINK_OK);

    elms_link_destroy(l);
    stop_server(srv);
}

static void test_hangup(void)
{
    int port = free_port();
    pid_t srv = start_server(port);
    elms_link_t *l = make_link(port, 10000, 30000, 500, 20, 80);
    uint8_t buf[16];
    uint32_t n;
    int retry;

    CHECK(elms_link_ensure(l, &retry) == ELMS_LINK_OK);
    CHECK(req(l, ELMS_MSG_HELLO, "bye", 3, buf, sizeof(buf), &n) == ELMS_LINK_CLOSED);
    CHECK(!elms_link_connected(l));
    CHECK(req(l, ELMS_MSG_GET_SYSINFO, "x", 1, buf, sizeof(buf), &n) == ELMS_LINK_CLOSED);

    CHECK(elms_link_ensure(l, &retry) == ELMS_LINK_OK);     /* the server is alive */
    CHECK(req(l, ELMS_MSG_GET_SYSINFO, "x", 1, buf, sizeof(buf), &n) == ELMS_LINK_OK);

    elms_link_destroy(l);
    stop_server(srv);
}

static void test_backoff(void)
{
    static const int lo[4] = { 16, 32, 64, 64 };
    static const int hi[4] = { 24, 48, 96, 96 };
    int port = free_port();                     /* nothing listens here */
    elms_link_t *l = make_link(port, 10000, 30000, 500, 20, 80);
    elms_link_stats_t st;

    for (int i = 0; i < 4; i++) {
        int retry = 0, again = 0;

        CHECK(elms_link_ensure(l, &retry) == ELMS_LINK_ERR);
        printf("attempt %d failed, retry in %d ms (allowed %d..%d)\n",
               i + 1, retry, lo[i], hi[i]);
        CHECK(retry >= lo[i] && retry <= hi[i]);

        CHECK(elms_link_ensure(l, &again) == ELMS_LINK_WAIT);   /* too early */
        CHECK(again > 0 && again <= retry);

        usleep((useconds_t)(retry + 2) * 1000);
    }
    elms_link_stats(l, &st);
    CHECK(st.connect_failures == 4);

    elms_link_destroy(l);
}

static void test_reconnect(void)
{
    int port = free_port();
    pid_t srv = start_server(port);
    elms_link_t *l = make_link(port, 10000, 30000, 500, 20, 80);
    uint8_t buf[16];
    uint32_t n;
    int retry = 0;
    elms_link_stats_t st;

    CHECK(elms_link_ensure(l, &retry) == ELMS_LINK_OK);
    CHECK(req(l, ELMS_MSG_GET_SYSINFO, "a", 1, buf, sizeof(buf), &n) == ELMS_LINK_OK);

    stop_server(srv);                           /* the agent dies */
    CHECK(req(l, ELMS_MSG_GET_SYSINFO, "b", 1, buf, sizeof(buf), &n) == ELMS_LINK_CLOSED);
    CHECK(!elms_link_connected(l));

    CHECK(elms_link_ensure(l, &retry) == ELMS_LINK_ERR);    /* nobody home */
    elms_link_stats(l, &st);
    CHECK(st.connect_failures == 1);

    srv = start_server(port);                   /* the agent comes back */
    usleep((useconds_t)(retry + 2) * 1000);
    CHECK(elms_link_ensure(l, &retry) == ELMS_LINK_OK);
    elms_link_stats(l, &st);
    CHECK(st.connects == 2 && st.connect_failures == 0);
    CHECK(req(l, ELMS_MSG_GET_SYSINFO, "c", 1, buf, sizeof(buf), &n) == ELMS_LINK_OK);

    elms_link_destroy(l);
    stop_server(srv);
}

static void test_keepalive(void)
{
    int port = free_port();
    pid_t srv = start_server(port);
    elms_link_t *l = make_link(port, 100, 1000, 500, 20, 80);
    elms_link_stats_t st;
    int retry;

    CHECK(elms_link_ensure(l, &retry) == ELMS_LINK_OK);
    CHECK(elms_link_wait(l, 550) == ELMS_LINK_OK);

    elms_link_stats(l, &st);
    printf("550 ms idle: %u pings sent, %u pongs received\n",
           st.pings_sent, st.pongs_received);
    CHECK(st.pings_sent >= 4 && st.pings_sent <= 6);
    CHECK(st.pongs_received + 1 >= st.pings_sent &&
          st.pongs_received <= st.pings_sent);

    elms_link_destroy(l);
    stop_server(srv);
}

static void test_dead_peer(void)
{
    int port = free_port();
    pid_t srv = start_server(port);
    elms_link_t *l = make_link(port, 100, 400, 500, 20, 80);
    uint8_t buf[16];
    uint32_t n;
    int retry;

    CHECK(elms_link_ensure(l, &retry) == ELMS_LINK_OK);
    CHECK(req(l, ELMS_MSG_GET_SYSINFO, "x", 1, buf, sizeof(buf), &n) == ELMS_LINK_OK);

    kill(srv, SIGSTOP);                         /* a hung process: socket stays open */
    long long t0 = elms_now_ms();
    int rc = elms_link_wait(l, 3000);
    long long dt = elms_now_ms() - t0;
    printf("hung peer declared dead after %lld ms (dead_ms 400)\n", dt);

    CHECK(rc == ELMS_LINK_CLOSED);
    CHECK(dt >= 300 && dt < 900);
    CHECK(!elms_link_connected(l));

    kill(srv, SIGCONT);
    elms_link_destroy(l);
    stop_server(srv);
}

int main(void)
{
    test_requests();
    test_timeout();
    test_hangup();
    test_backoff();
    test_reconnect();
    test_keepalive();
    test_dead_peer();

    printf("%d checks, %d failed\n", g_run, g_fail);
    return g_fail != 0;
}
