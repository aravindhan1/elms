#include <stdio.h>
#include <string.h>

#include "elms_proto.h"

static int g_run, g_fail;

#define CHECK(cond) \
    do { \
        g_run++; \
        if (!(cond)) { \
            g_fail++; \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        } \
    } while (0)

static int enc(uint8_t *out, size_t cap, uint8_t type, uint32_t id,
               const char *payload)
{
    return elms_proto_encode(out, cap, type, 0, id, payload,
                             (uint32_t)strlen(payload));
}

static void test_crc(void)
{
    CHECK(elms_crc32("123456789", 9) == 0xCBF43926u);   /* the standard check value */
    CHECK(elms_crc32("", 0) == 0u);

    uint32_t part = elms_crc32_update(0, "1234", 4);
    CHECK(elms_crc32_update(part, "56789", 5) == 0xCBF43926u);
}

static void test_roundtrip(void)
{
    uint8_t buf[256];
    int n = enc(buf, sizeof(buf), ELMS_MSG_PING, 0x01020304u, "hello");
    CHECK(n == 21);
    if (n <= 0)
        return;

    CHECK(buf[0] == 0xE1 && buf[1] == 1 && buf[2] == ELMS_MSG_PING);
    CHECK(buf[4] == 0 && buf[5] == 0 && buf[6] == 0 && buf[7] == 5);
    CHECK(buf[8] == 1 && buf[9] == 2 && buf[10] == 3 && buf[11] == 4);

    elms_msg_t m;
    size_t used = 0;
    CHECK(elms_proto_decode(buf, (size_t)n, 1024, &m, &used) == ELMS_PROTO_OK);
    CHECK(used == (size_t)n);
    CHECK(m.type == ELMS_MSG_PING);
    CHECK(m.request_id == 0x01020304u);
    CHECK(m.payload_len == 5);
    CHECK(memcmp(m.payload, "hello", 5) == 0);

    /* empty payload is legal */
    n = enc(buf, sizeof(buf), ELMS_MSG_PONG, 9, "");
    CHECK(n == 16);
    CHECK(elms_proto_decode(buf, (size_t)n, 1024, &m, &used) == ELMS_PROTO_OK);
    CHECK(m.payload_len == 0);
}

static void test_partial(void)
{
    uint8_t buf[64];
    int n = enc(buf, sizeof(buf), ELMS_MSG_GET_SYSINFO, 5, "abc");
    CHECK(n == 19);
    if (n <= 0)
        return;

    for (size_t k = 0; k < (size_t)n; k++) {            /* every prefix */
        elms_msg_t m;
        size_t used = 123;
        CHECK(elms_proto_decode(buf, k, 1024, &m, &used) == ELMS_PROTO_NEED_MORE);
        CHECK(used == 0);
    }
}

static void test_two_frames(void)
{
    uint8_t buf[128];
    int a = enc(buf, sizeof(buf), ELMS_MSG_PING, 1, "one");
    int b = enc(buf + a, sizeof(buf) - (size_t)a, ELMS_MSG_PONG, 2, "two!");
    CHECK(a > 0 && b > 0);
    if (a <= 0 || b <= 0)
        return;

    elms_msg_t m;
    size_t used = 0;
    CHECK(elms_proto_decode(buf, (size_t)(a + b), 1024, &m, &used) == ELMS_PROTO_OK);
    CHECK(used == (size_t)a);
    CHECK(m.request_id == 1);

    size_t off = used;
    CHECK(elms_proto_decode(buf + off, (size_t)(a + b) - off, 1024, &m, &used) == ELMS_PROTO_OK);
    CHECK(used == (size_t)b);
    CHECK(m.request_id == 2);
    CHECK(m.payload_len == 4);
}

static void test_rejects(void)
{
    uint8_t good[64], b[64];
    elms_msg_t m;
    size_t used;

    int n = enc(good, sizeof(good), ELMS_MSG_PING, 1, "abc");
    CHECK(n == 19);
    if (n <= 0)
        return;
    size_t len = (size_t)n;

    memcpy(b, good, len);  b[0] ^= 0xFF;
    CHECK(elms_proto_decode(b, 1, 1024, &m, &used) == ELMS_PROTO_BAD_MAGIC);
    CHECK(elms_proto_decode(b, len, 1024, &m, &used) == ELMS_PROTO_BAD_MAGIC);

    memcpy(b, good, len);  b[1] = 2;
    CHECK(elms_proto_decode(b, len, 1024, &m, &used) == ELMS_PROTO_BAD_VERSION);

    memcpy(b, good, len);  b[2] = 0;
    CHECK(elms_proto_decode(b, len, 1024, &m, &used) == ELMS_PROTO_BAD_TYPE);
    b[2] = ELMS_MSG_TYPE_MAX + 1;
    CHECK(elms_proto_decode(b, len, 1024, &m, &used) == ELMS_PROTO_BAD_TYPE);

    memcpy(b, good, len);  b[3] = 0x80;
    CHECK(elms_proto_decode(b, len, 1024, &m, &used) == ELMS_PROTO_BAD_FLAGS);

    memcpy(b, good, len);  b[len - 1] ^= 1;             /* inside the CRC */
    CHECK(elms_proto_decode(b, len, 1024, &m, &used) == ELMS_PROTO_BAD_CRC);

    memcpy(b, good, len);  b[ELMS_PROTO_HDR_LEN] ^= 1;  /* inside the payload */
    CHECK(elms_proto_decode(b, len, 1024, &m, &used) == ELMS_PROTO_BAD_CRC);

    CHECK(elms_proto_decode(NULL, 0, 1024, &m, &used) == ELMS_PROTO_NEED_MORE);
    CHECK(elms_proto_decode(good, len, 1024, NULL, &used) == ELMS_PROTO_BAD_ARG);
}

static void test_limits(void)
{
    static uint8_t buf[2048 + 16];
    static char payload[2048];
    elms_msg_t m;
    size_t used;

    memset(payload, 'x', sizeof(payload));

    int n = elms_proto_encode(buf, sizeof(buf), ELMS_MSG_EVENT, 0, 1, payload, 1024);
    CHECK(n == 1040);
    CHECK(elms_proto_decode(buf, (size_t)n, 1024, &m, &used) == ELMS_PROTO_OK);
    CHECK(elms_proto_decode(buf, (size_t)n, 1023, &m, &used) == ELMS_PROTO_TOO_LARGE);

    /* header alone is enough to reject: we do not wait for the payload */
    CHECK(elms_proto_decode(buf, 12, 1023, &m, &used) == ELMS_PROTO_TOO_LARGE);
    CHECK(elms_proto_decode(buf, 12, 1024, &m, &used) == ELMS_PROTO_NEED_MORE);

    const uint8_t huge[12] = { 0xE1, 1, ELMS_MSG_PING, 0,
                               0xFF, 0xFF, 0xFF, 0xFF, 0, 0, 0, 1 };
    CHECK(elms_proto_decode(huge, 12, 65536, &m, &used) == ELMS_PROTO_TOO_LARGE);

    /* the encoder refuses bad input too */
    CHECK(elms_proto_encode(buf, 10, ELMS_MSG_PING, 0, 1, "abc", 3) < 0);
    CHECK(elms_proto_encode(buf, sizeof(buf), 0, 0, 1, NULL, 0) < 0);
    CHECK(elms_proto_encode(buf, sizeof(buf), ELMS_MSG_PING, 0x80, 1, NULL, 0) < 0);
    CHECK(elms_proto_encode(buf, sizeof(buf), ELMS_MSG_PING, 0, 1, NULL, 5) < 0);
}

static void test_bitflips(void)
{
    uint8_t good[64], b[64];
    int n = enc(good, sizeof(good), ELMS_MSG_SERVICE_ACTION, 99, "restart nginx");
    CHECK(n > 0);
    if (n <= 0)
        return;

    int accepted = 0;
    for (size_t bit = 0; bit < (size_t)n * 8; bit++) {
        elms_msg_t m;
        size_t used;

        memcpy(b, good, (size_t)n);
        b[bit / 8] ^= (uint8_t)(1u << (bit % 8));
        if (elms_proto_decode(b, (size_t)n, 1024, &m, &used) == ELMS_PROTO_OK)
            accepted++;
    }
    CHECK(accepted == 0);           /* no single flipped bit may slip through */
}

/* The same loop the epoll server uses: bytes arrive in odd-sized chunks. */
static void test_stream(void)
{
    uint8_t wire[8192];
    size_t wlen = 0;
    const int frames = 40;

    for (int i = 0; i < frames; i++) {
        char p[64];
        int pl = snprintf(p, sizeof(p), "message number %d", i);
        int n = elms_proto_encode(wire + wlen, sizeof(wire) - wlen,
                                  ELMS_MSG_EVENT, 0, (uint32_t)i, p, (uint32_t)pl);
        CHECK(n > 0);
        if (n <= 0)
            return;
        wlen += (size_t)n;
    }

    uint8_t rx[4096];
    size_t rlen = 0, fed = 0;
    int got = 0;
    uint32_t seed = 12345;

    while (fed < wlen) {
        seed = seed * 1103515245u + 12345u;
        size_t chunk = 1 + (seed >> 16) % 37;
        if (chunk > wlen - fed)
            chunk = wlen - fed;
        if (chunk > sizeof(rx) - rlen)
            break;

        memcpy(rx + rlen, wire + fed, chunk);
        rlen += chunk;
        fed  += chunk;

        for (;;) {
            elms_msg_t m;
            size_t used = 0;
            int r = elms_proto_decode(rx, rlen, 1024, &m, &used);

            if (r == ELMS_PROTO_NEED_MORE)
                break;
            CHECK(r == ELMS_PROTO_OK);
            if (r != ELMS_PROTO_OK)
                return;

            CHECK(m.request_id == (uint32_t)got);
            got++;
            memmove(rx, rx + used, rlen - used);
            rlen -= used;
        }
    }
    CHECK(got == frames);
    CHECK(rlen == 0);
}

static void test_flags_and_ids(void)
{
    uint8_t buf[64];
    elms_msg_t m;
    size_t used = 0;

    int n = elms_proto_encode(buf, sizeof(buf), ELMS_MSG_HELLO_ACK,
                              ELMS_FLAG_RESPONSE, 0u, "ok", 2);
    CHECK(n == 18);
    CHECK(elms_proto_decode(buf, (size_t)n, 1024, &m, &used) == ELMS_PROTO_OK);
    CHECK(m.flags == ELMS_FLAG_RESPONSE);
    CHECK(m.request_id == 0u);
    CHECK(m.payload_len == 2 && memcmp(m.payload, "ok", 2) == 0);

    n = elms_proto_encode(buf, sizeof(buf), ELMS_MSG_ERROR,
                          ELMS_FLAG_RESPONSE, 0xFFFFFFFFu, "err", 3);
    CHECK(n == 19);
    CHECK(elms_proto_decode(buf, (size_t)n, 1024, &m, &used) == ELMS_PROTO_OK);
    CHECK(m.flags == ELMS_FLAG_RESPONSE);
    CHECK(m.request_id == 0xFFFFFFFFu);
    CHECK(m.payload_len == 3 && memcmp(m.payload, "err", 3) == 0);
}

int main(void)
{
    test_crc();
    test_roundtrip();
    test_partial();
    test_two_frames();
    test_rejects();
    test_limits();
    test_bitflips();
    test_stream();
    test_flags_and_ids();

    printf("%d checks, %d failed\n", g_run, g_fail);
    return g_fail != 0;
}
