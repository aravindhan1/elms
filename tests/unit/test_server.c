#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "elms_server.h"

static int g_run, g_fail;

static int check_(int cond, const char *expr, int line)
{
    g_run++;
    if (!cond) {
        g_fail++;
        printf("FAIL line %d: %s\n", line, expr);
    }
    return cond;
}
#define CHECK(c) check_((c) != 0, #c, __LINE__)

typedef struct {
    int connects, closes, messages;
    elms_close_reason_t last_reason;
} stats_t;

static void on_connect(elms_client_t *c, void *arg)
{
    (void)c;
    ((stats_t *)arg)->connects++;
}

static void on_close(elms_client_t *c, elms_close_reason_t why, void *arg)
{
    (void)c;
    stats_t *st = arg;
    st->closes++;
    st->last_reason = why;
}

static void on_message(elms_client_t *c, const elms_msg_t *m, void *arg)
{
    ((stats_t *)arg)->messages++;

    if (m->type == ELMS_MSG_HELLO) {            /* "close me" request */
        elms_client_close(c);
        return;
    }
    if (m->type == ELMS_MSG_GET_LOGS) {         /* small request, big answer */
        static uint8_t big[1000];
        memset(big, 'x', sizeof(big));
        elms_client_send(c, m->type, ELMS_FLAG_RESPONSE, m->request_id,
                         big, sizeof(big));
        return;
    }
    elms_client_send(c, m->type, ELMS_FLAG_RESPONSE, m->request_id,
                     m->payload, m->payload_len);
}

typedef struct {
    elms_loop_t    loop;
    elms_server_t *srv;
    stats_t        st;
} fx_t;

static void fx_start(fx_t *f, int max_clients, int idle_ms)
{
    memset(f, 0, sizeof(*f));
    if (elms_loop_init(&f->loop) != 0) {
        perror("loop");
        exit(2);
    }

    elms_server_cfg_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.bind_ip = "127.0.0.1";
    cfg.port = 0;
    cfg.max_clients = max_clients;
    cfg.max_request_payload = 1024;
    cfg.out_cap = 4096;
    cfg.idle_timeout_ms = idle_ms;
    cfg.sweep_ms = 20;
    cfg.on_connect = on_connect;
    cfg.on_message = on_message;
    cfg.on_close = on_close;
    cfg.arg = &f->st;

    f->srv = elms_server_create(&f->loop, &cfg);
    if (f->srv == NULL) {
        perror("server");
        exit(2);
    }
}

static void fx_stop(fx_t *f)
{
    elms_server_destroy(f->srv);
    elms_loop_close(&f->loop);
}

static int client_connect(int port)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in a;

    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port = htons((uint16_t)port);
    inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
    if (fd < 0 || connect(fd, (struct sockaddr *)&a, sizeof(a)) != 0) {
        perror("connect");
        exit(2);
    }
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
    return fd;
}

static void send_msg(elms_conn_t *c, uint8_t type, uint32_t id, const char *p)
{
    CHECK(elms_conn_send(c, type, 0, id, p, (uint32_t)strlen(p)) == ELMS_CONN_OK);
    CHECK(elms_conn_flush(c, NULL) == ELMS_CONN_OK);
}

/* Run the server and read from the client until a frame arrives.
 * 0 = got a frame, 1 = timeout, -2 = the server closed the connection. */
static int wait_msg(fx_t *f, elms_conn_t *c, elms_msg_t *m, int max_ms)
{
    long long end = elms_now_ms() + max_ms;

    while (elms_now_ms() < end) {
        elms_loop_run_once(&f->loop, 5);
        int r = elms_conn_fill(c);
        if (r == ELMS_CONN_CLOSED || r == ELMS_CONN_ERR)
            return -2;
        if (elms_conn_next(c, m) == ELMS_PROTO_OK)
            return 0;
    }
    return 1;
}

static int wait_closed(fx_t *f, elms_conn_t *c, int max_ms)
{
    elms_msg_t m;
    return wait_msg(f, c, &m, max_ms) == -2;
}

static void test_echo_and_ping(void)
{
    fx_t f;
    elms_conn_t c;
    elms_msg_t m;

    memset(&m, 0, sizeof(m));
    fx_start(&f, 4, 0);
    CHECK(elms_conn_init(&c, client_connect(elms_server_port(f.srv)), 4096, 4096) == 0);

    send_msg(&c, ELMS_MSG_GET_SYSINFO, 5, "abc");
    if (CHECK(wait_msg(&f, &c, &m, 1000) == 0)) {
        CHECK(m.type == ELMS_MSG_GET_SYSINFO && m.request_id == 5);
        CHECK((m.flags & ELMS_FLAG_RESPONSE) != 0);
        CHECK(m.payload_len == 3 && memcmp(m.payload, "abc", 3) == 0);
    }

    send_msg(&c, ELMS_MSG_PING, 9, "p");
    if (CHECK(wait_msg(&f, &c, &m, 1000) == 0)) {
        CHECK(m.type == ELMS_MSG_PONG && m.request_id == 9);
        CHECK(m.payload_len == 1 && m.payload[0] == 'p');
    }

    CHECK(f.st.connects == 1);
    CHECK(f.st.messages == 1);          /* the PING never reached on_message */

    elms_conn_close(&c);
    fx_stop(&f);
}

static void test_two_clients(void)
{
    fx_t f;
    elms_conn_t idle, active;
    elms_msg_t m;

    memset(&m, 0, sizeof(m));
    fx_start(&f, 4, 0);
    int port = elms_server_port(f.srv);
    CHECK(elms_conn_init(&idle, client_connect(port), 4096, 4096) == 0);
    CHECK(elms_conn_init(&active, client_connect(port), 4096, 4096) == 0);

    send_msg(&active, ELMS_MSG_GET_SYSINFO, 1, "hi");      /* idle one blocks nobody */
    if (CHECK(wait_msg(&f, &active, &m, 1000) == 0))
        CHECK(m.request_id == 1);

    for (int i = 0; i < 5; i++)
        elms_loop_run_once(&f.loop, 5);
    CHECK(elms_server_client_count(f.srv) == 2);
    CHECK(f.st.connects == 2);

    elms_conn_close(&idle);
    elms_conn_close(&active);
    fx_stop(&f);
}

static void hostile(const void *bytes, size_t len, elms_close_reason_t expect)
{
    fx_t f;
    elms_conn_t c;

    fx_start(&f, 4, 0);
    int fd = client_connect(elms_server_port(f.srv));
    CHECK(send(fd, bytes, len, MSG_NOSIGNAL) == (ssize_t)len);
    CHECK(elms_conn_init(&c, fd, 4096, 4096) == 0);

    CHECK(wait_closed(&f, &c, 1000));
    CHECK(f.st.closes == 1);
    CHECK(f.st.last_reason == expect);

    elms_conn_close(&c);
    fx_stop(&f);
}

static void test_hostile_inputs(void)
{
    const char *http = "GET / HTTP/1.0\r\n\r\n";
    hostile(http, strlen(http), ELMS_CLOSE_PROTOCOL);               /* bad magic */

    const uint8_t huge[12] = { 0xE1, 1, ELMS_MSG_PING, 0,
                               0, 0, 0x13, 0x88, 0, 0, 0, 1 };      /* 5000 > 1024 */
    hostile(huge, sizeof(huge), ELMS_CLOSE_PROTOCOL);

    uint8_t frame[64];
    int n = elms_proto_encode(frame, sizeof(frame), ELMS_MSG_PING, 0, 1, "abc", 3);
    CHECK(n == 19);
    frame[n - 1] ^= 1;                                               /* bad CRC */
    hostile(frame, (size_t)n, ELMS_CLOSE_PROTOCOL);
}

static void test_peer_close_and_server_close(void)
{
    fx_t f;
    elms_conn_t c;

    fx_start(&f, 4, 0);
    CHECK(elms_conn_init(&c, client_connect(elms_server_port(f.srv)), 4096, 4096) == 0);
    send_msg(&c, ELMS_MSG_PING, 1, "x");
    elms_msg_t m;
    CHECK(wait_msg(&f, &c, &m, 1000) == 0);
    elms_conn_close(&c);                                    /* the client leaves */
    for (int i = 0; i < 50 && f.st.closes == 0; i++)
        elms_loop_run_once(&f.loop, 10);
    CHECK(f.st.closes == 1 && f.st.last_reason == ELMS_CLOSE_PEER);
    fx_stop(&f);

    fx_start(&f, 4, 0);                                     /* callback closes the client */
    CHECK(elms_conn_init(&c, client_connect(elms_server_port(f.srv)), 4096, 4096) == 0);
    send_msg(&c, ELMS_MSG_HELLO, 1, "bye");
    CHECK(wait_closed(&f, &c, 1000));
    CHECK(f.st.closes == 1 && f.st.last_reason == ELMS_CLOSE_SERVER);
    elms_conn_close(&c);
    fx_stop(&f);
}

static void test_idle_timeout(void)
{
    fx_t f;
    elms_conn_t idle, active;
    elms_msg_t m;

    memset(&m, 0, sizeof(m));
    fx_start(&f, 4, 300);
    int port = elms_server_port(f.srv);
    CHECK(elms_conn_init(&idle, client_connect(port), 4096, 4096) == 0);
    long long t_idle0 = elms_now_ms();
    long long t_idle_closed = -1;
    CHECK(elms_conn_init(&active, client_connect(port), 4096, 4096) == 0);

    for (int i = 0; i < 12; i++) {                          /* about 600 ms */
        send_msg(&active, ELMS_MSG_PING, (uint32_t)i, "x");
        CHECK(wait_msg(&f, &active, &m, 500) == 0);
        if (f.st.closes == 1 && t_idle_closed < 0)
            t_idle_closed = elms_now_ms() - t_idle0;
        usleep(50 * 1000);
    }
    if (f.st.closes == 1 && t_idle_closed < 0)
        t_idle_closed = elms_now_ms() - t_idle0;
    printf("idle client closed after %lld ms (expected 300..320 ms)\n", t_idle_closed);

    CHECK(f.st.closes == 1);
    CHECK(f.st.last_reason == ELMS_CLOSE_IDLE);
    CHECK(elms_server_client_count(f.srv) == 1);
    CHECK(wait_closed(&f, &idle, 500));

    elms_conn_close(&idle);
    elms_conn_close(&active);
    fx_stop(&f);
}

static void test_client_limit(void)
{
    fx_t f;
    elms_conn_t c1, c2, c3;
    elms_msg_t m;

    memset(&m, 0, sizeof(m));
    fx_start(&f, 2, 0);
    int port = elms_server_port(f.srv);
    CHECK(elms_conn_init(&c1, client_connect(port), 4096, 4096) == 0);
    CHECK(elms_conn_init(&c2, client_connect(port), 4096, 4096) == 0);
    for (int i = 0; i < 5; i++)
        elms_loop_run_once(&f.loop, 5);

    CHECK(elms_conn_init(&c3, client_connect(port), 4096, 4096) == 0);
    CHECK(wait_closed(&f, &c3, 1000));
    CHECK(elms_server_client_count(f.srv) == 2);
    CHECK(f.st.connects == 2);

    send_msg(&c1, ELMS_MSG_PING, 1, "a");                   /* the first two still work */
    CHECK(wait_msg(&f, &c1, &m, 1000) == 0);

    elms_conn_close(&c1);
    elms_conn_close(&c2);
    elms_conn_close(&c3);
    fx_stop(&f);
}

static void test_slow_consumer(void)
{
    fx_t f;
    elms_conn_t c;
    int sent = 0;

    fx_start(&f, 4, 0);
    int cfd = client_connect(elms_server_port(f.srv));
    int rcvbuf = 4096;
    setsockopt(cfd, SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof(rcvbuf));
    CHECK(elms_conn_init(&c, cfd, 4096, 8 * 1024 * 1024) == 0);

    /* Burst requests without blocking 1 ms per tick */
    for (int i = 0; i < 200000 && f.st.closes == 0; i++) {
        if (elms_conn_send(&c, ELMS_MSG_GET_LOGS, 0, (uint32_t)i, "go", 2) == ELMS_CONN_OK)
            sent++;
        if ((i & 63) == 63) {
            elms_conn_flush(&c, NULL);
            elms_loop_run_once(&f.loop, 0);
        }
    }
    while (f.st.closes == 0 && elms_loop_run_once(&f.loop, 5) > 0)
        elms_conn_flush(&c, NULL);

    CHECK(f.st.closes == 1);
    CHECK(f.st.last_reason == ELMS_CLOSE_SLOW);
    CHECK(sent > 100);
    printf("slow consumer dropped after %d requests\n", sent);

    elms_conn_close(&c);
    fx_stop(&f);
}

static void test_swap_remove(void)
{
    fx_t f;
    elms_conn_t c1, c2, c3;

    fx_start(&f, 4, 0);
    int port = elms_server_port(f.srv);
    CHECK(elms_conn_init(&c1, client_connect(port), 4096, 4096) == 0);
    CHECK(elms_conn_init(&c2, client_connect(port), 4096, 4096) == 0);
    CHECK(elms_conn_init(&c3, client_connect(port), 4096, 4096) == 0);
    for (int i = 0; i < 5; i++)
        elms_loop_run_once(&f.loop, 5);
    CHECK(elms_server_client_count(f.srv) == 3);

    /* Close c1 (slot 0): c3 (slot 2) swap-moves into slot 0 */
    elms_conn_close(&c1);
    for (int i = 0; i < 20 && f.st.closes < 1; i++)
        elms_loop_run_once(&f.loop, 5);
    CHECK(elms_server_client_count(f.srv) == 2);

    /* Now close c3 (which is in slot 0): without updating c3->slot = 0,
     * destroy_client swaps s->clients[1] into slot 2 and leaves NULL in slot 0 */
    elms_conn_close(&c3);
    for (int i = 0; i < 20 && f.st.closes < 2; i++)
        elms_loop_run_once(&f.loop, 5);
    CHECK(elms_server_client_count(f.srv) == 1);

    elms_conn_close(&c2);
    fx_stop(&f);
}

int main(void)
{
    test_echo_and_ping();
    test_two_clients();
    test_hostile_inputs();
    test_peer_close_and_server_close();
    test_idle_timeout();
    test_client_limit();
    test_slow_consumer();
    test_swap_remove();

    printf("%d checks, %d failed\n", g_run, g_fail);
    return g_fail != 0;
}
