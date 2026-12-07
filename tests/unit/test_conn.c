#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "elms_conn.h"

static int g_run, g_fail;

#define CHECK(cond) \
    do { \
        g_run++; \
        if (!(cond)) { \
            g_fail++; \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        } \
    } while (0)

static void make_pair(int sv[2])
{
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0, sv) != 0) {
        perror("socketpair");
        exit(2);
    }
}

static void test_basic(void)
{
    int sv[2];
    elms_conn_t a, b;
    elms_msg_t m;
    int pend = 1;

    make_pair(sv);
    CHECK(elms_conn_init(&a, sv[0], 1024, 4096) == 0);
    CHECK(elms_conn_init(&b, sv[1], 1024, 4096) == 0);

    CHECK(elms_conn_send(&a, ELMS_MSG_PING, 0, 7, "hello", 5) == ELMS_CONN_OK);
    CHECK(elms_conn_out_pending(&a) == 1);
    CHECK(elms_conn_flush(&a, &pend) == ELMS_CONN_OK && pend == 0);
    CHECK(elms_conn_out_pending(&a) == 0);

    CHECK(elms_conn_fill(&b) == ELMS_CONN_OK);
    CHECK(elms_conn_next(&b, &m) == ELMS_PROTO_OK);
    CHECK(m.type == ELMS_MSG_PING && m.request_id == 7);
    CHECK(m.payload_len == 5 && memcmp(m.payload, "hello", 5) == 0);
    CHECK(elms_conn_next(&b, &m) == ELMS_PROTO_NEED_MORE);

    elms_conn_close(&a);
    elms_conn_close(&b);
    elms_conn_close(&b);                    /* a second close must be harmless */
}

static void test_trickle(void)
{
    int sv[2];
    elms_conn_t b;
    elms_msg_t m;
    uint8_t wire[64];

    make_pair(sv);
    CHECK(elms_conn_init(&b, sv[1], 1024, 4096) == 0);

    int n = elms_proto_encode(wire, sizeof(wire), ELMS_MSG_GET_SYSINFO, 0, 3,
                              "abc", 3);
    CHECK(n == 19);

    for (int i = 0; i < n; i++) {           /* one byte at a time */
        CHECK(write(sv[0], wire + i, 1) == 1);
        CHECK(elms_conn_fill(&b) == ELMS_CONN_OK);

        int r = elms_conn_next(&b, &m);
        CHECK(r == ((i < n - 1) ? ELMS_PROTO_NEED_MORE : ELMS_PROTO_OK));
    }
    CHECK(m.request_id == 3 && memcmp(m.payload, "abc", 3) == 0);

    close(sv[0]);
    elms_conn_close(&b);
}

static void test_two_frames(void)
{
    int sv[2];
    elms_conn_t a, b;
    elms_msg_t m;

    make_pair(sv);
    CHECK(elms_conn_init(&a, sv[0], 1024, 4096) == 0);
    CHECK(elms_conn_init(&b, sv[1], 1024, 4096) == 0);

    CHECK(elms_conn_send(&a, ELMS_MSG_PING, 0, 1, "one", 3) == ELMS_CONN_OK);
    CHECK(elms_conn_send(&a, ELMS_MSG_PONG, ELMS_FLAG_RESPONSE, 2, "two!", 4) == ELMS_CONN_OK);
    CHECK(elms_conn_flush(&a, NULL) == ELMS_CONN_OK);

    CHECK(elms_conn_fill(&b) == ELMS_CONN_OK);
    CHECK(elms_conn_next(&b, &m) == ELMS_PROTO_OK && m.request_id == 1);
    CHECK(elms_conn_next(&b, &m) == ELMS_PROTO_OK && m.request_id == 2);
    CHECK(m.flags == ELMS_FLAG_RESPONSE && m.payload_len == 4);
    CHECK(elms_conn_next(&b, &m) == ELMS_PROTO_NEED_MORE);

    elms_conn_close(&a);
    elms_conn_close(&b);
}

static void test_hostile_input(void)
{
    int sv[2];
    elms_conn_t b;
    elms_msg_t m;

    make_pair(sv);
    CHECK(elms_conn_init(&b, sv[1], 1024, 4096) == 0);

    /* valid header that announces 5000 bytes, while we accept at most 1024 */
    const uint8_t hdr[12] = { 0xE1, 1, ELMS_MSG_PING, 0,
                              0, 0, 0x13, 0x88, 0, 0, 0, 1 };
    CHECK(write(sv[0], hdr, sizeof(hdr)) == (ssize_t)sizeof(hdr));
    CHECK(elms_conn_fill(&b) == ELMS_CONN_OK);
    CHECK(elms_conn_next(&b, &m) == ELMS_PROTO_TOO_LARGE);

    close(sv[0]);
    elms_conn_close(&b);
}

static void test_peer_close(void)
{
    int sv[2];
    elms_conn_t b;

    make_pair(sv);
    CHECK(elms_conn_init(&b, sv[1], 1024, 4096) == 0);
    CHECK(elms_conn_fill(&b) == ELMS_CONN_OK);      /* nothing yet: not an error */

    close(sv[0]);
    CHECK(elms_conn_fill(&b) == ELMS_CONN_CLOSED);

    elms_conn_close(&b);
}

static void test_slow_peer(void)
{
    static char big[5000];
    int sv[2];
    elms_conn_t a;
    int r, ok = 0, pend = 1;

    memset(big, 'x', sizeof(big));
    make_pair(sv);
    CHECK(elms_conn_init(&a, sv[0], 1024, 4096) == 0);

    while (ok < 100 &&
           (r = elms_conn_send(&a, ELMS_MSG_EVENT, 0, 1, big, 1000)) == ELMS_CONN_OK)
        ok++;
    CHECK(ok == 4);                         /* 4 x 1016 = 4064 <= 4096 */
    CHECK(r == ELMS_CONN_FULL);

    /* bigger than the whole buffer: "never", not "not yet" */
    CHECK(elms_conn_send(&a, ELMS_MSG_EVENT, 0, 1, big, 5000) == ELMS_CONN_ERR);

    CHECK(elms_conn_flush(&a, &pend) == ELMS_CONN_OK && pend == 0);
    CHECK(elms_conn_send(&a, ELMS_MSG_EVENT, 0, 1, big, 1000) == ELMS_CONN_OK);

    close(sv[1]);
    elms_conn_close(&a);
}

static void test_out_cap_boundary(void)
{
    int sv[2];
    elms_conn_t a;
    char buf[20];

    memset(buf, 'z', sizeof(buf));
    make_pair(sv);
    CHECK(elms_conn_init(&a, sv[0], 1024, 32) == 0);

    /* 16 + 16 == 32 (exact out_cap): fits */
    CHECK(elms_conn_send(&a, ELMS_MSG_PING, 0, 1, buf, 16) == ELMS_CONN_OK);
    CHECK(elms_conn_flush(&a, NULL) == ELMS_CONN_OK);

    /* 16 + 17 == 33 (out_cap + 1): never fits */
    CHECK(elms_conn_send(&a, ELMS_MSG_PING, 0, 2, buf, 17) == ELMS_CONN_ERR);

    close(sv[1]);
    elms_conn_close(&a);
}

static void test_split_second_frame(void)
{
    int sv[2];
    elms_conn_t b;
    elms_msg_t m;
    uint8_t wire[128];

    make_pair(sv);
    CHECK(elms_conn_init(&b, sv[1], 1024, 4096) == 0);

    int n1 = elms_proto_encode(wire, sizeof(wire), ELMS_MSG_PING, 0, 10, "first", 5);
    int n2 = elms_proto_encode(wire + n1, sizeof(wire) - (size_t)n1,
                               ELMS_MSG_PONG, ELMS_FLAG_RESPONSE, 20, "second", 6);
    CHECK(n1 == 21 && n2 == 22);

    /* Send frame 1 completely + first half (11 bytes) of frame 2 */
    int half = n1 + (n2 / 2);
    CHECK(write(sv[0], wire, (size_t)half) == half);
    CHECK(elms_conn_fill(&b) == ELMS_CONN_OK);
    CHECK(elms_conn_next(&b, &m) == ELMS_PROTO_OK && m.request_id == 10);
    CHECK(elms_conn_next(&b, &m) == ELMS_PROTO_NEED_MORE);

    /* Send remaining half of frame 2 */
    int rest = (n1 + n2) - half;
    CHECK(write(sv[0], wire + half, (size_t)rest) == rest);
    CHECK(elms_conn_fill(&b) == ELMS_CONN_OK);
    CHECK(elms_conn_next(&b, &m) == ELMS_PROTO_OK && m.request_id == 20);
    CHECK(m.payload_len == 6 && memcmp(m.payload, "second", 6) == 0);

    close(sv[0]);
    elms_conn_close(&b);
}

static void test_room_zero_without_drain(void)
{
    int sv[2];
    elms_conn_t b;
    uint8_t wire[64];

    make_pair(sv);
    /* max_payload = 16 -> in_cap = 16 + 16 = 32 bytes */
    CHECK(elms_conn_init(&b, sv[1], 16, 4096) == 0);

    int n1 = elms_proto_encode(wire, sizeof(wire), ELMS_MSG_PING, 0, 1, NULL, 0);
    int n2 = elms_proto_encode(wire + n1, sizeof(wire) - (size_t)n1,
                               ELMS_MSG_PING, 0, 2, "abcdef", 6);
    CHECK(n1 == 16 && n2 == 22);

    /* Write 16-byte frame 1 + first 16 bytes of frame 2 = 32 bytes (fills in_cap) */
    CHECK(write(sv[0], wire, 32) == 32);
    CHECK(elms_conn_fill(&b) == ELMS_CONN_OK);
    CHECK(b.in_len == b.in_cap);

    /* Call fill again WITHOUT draining via elms_conn_next: must return OK, not CLOSED */
    CHECK(elms_conn_fill(&b) == ELMS_CONN_OK);

    close(sv[0]);
    elms_conn_close(&b);
}

int main(void)
{
    test_basic();
    test_trickle();
    test_two_frames();
    test_hostile_input();
    test_peer_close();
    test_slow_peer();
    test_out_cap_boundary();
    test_split_second_frame();
    test_room_zero_without_drain();

    printf("%d checks, %d failed\n", g_run, g_fail);
    return g_fail != 0;
}
