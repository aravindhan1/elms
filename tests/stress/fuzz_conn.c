#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "elms_conn.h"

static uint64_t g_state = 1;

static uint32_t rnd(void)
{
    g_state ^= g_state >> 12;
    g_state ^= g_state << 25;
    g_state ^= g_state >> 27;
    return (uint32_t)((g_state * 0x2545F4914F6CDD1DULL) >> 32);
}

/* A stream of valid frames, written in random chunks into a connection with
 * a SMALL buffer. Every frame must come out, in order, with the right content. */
static void stream_round(void)
{
    int sv[2];
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0, sv) != 0)
        abort();

    elms_conn_t c;
    if (elms_conn_init(&c, sv[1], 64, 4096) != 0)       /* in_cap = 80 */
        abort();

    uint8_t  wire[2048];
    uint32_t plen_of[8];
    size_t   wlen = 0;
    int      nframes = 1 + (int)(rnd() % 8);

    for (int k = 0; k < nframes; k++) {
        uint8_t payload[64];
        uint32_t plen = rnd() % 65;

        for (uint32_t j = 0; j < plen; j++)
            payload[j] = (uint8_t)(k + j);
        plen_of[k] = plen;

        int n = elms_proto_encode(wire + wlen, sizeof(wire) - wlen,
                                  ELMS_MSG_EVENT, 0, (uint32_t)k, payload, plen);
        if (n < 0)
            abort();
        wlen += (size_t)n;
    }

    for (size_t off = 0; off < wlen; ) {                /* random chunks in */
        size_t chunk = 1 + rnd() % 40;
        if (chunk > wlen - off)
            chunk = wlen - off;
        if (write(sv[0], wire + off, chunk) != (ssize_t)chunk)
            abort();
        off += chunk;
    }

    int got = 0;
    for (int guard = 0; got < nframes && guard < 10000; guard++) {
        if (elms_conn_fill(&c) != ELMS_CONN_OK) {
            printf("stream: fill failed after %d frames\n", got);
            abort();
        }
        for (;;) {
            elms_msg_t m;
            int r = elms_conn_next(&c, &m);

            if (r == ELMS_PROTO_NEED_MORE)
                break;
            if (r != ELMS_PROTO_OK) {
                printf("stream: error %d on a valid stream\n", r);
                abort();
            }
            if (got >= nframes || m.request_id != (uint32_t)got ||
                m.payload_len != plen_of[got]) {
                printf("stream: wrong frame %d\n", got);
                abort();
            }
            for (uint32_t j = 0; j < m.payload_len; j++)
                if (m.payload[j] != (uint8_t)(got + j)) {
                    printf("stream: wrong payload byte, frame %d\n", got);
                    abort();
                }
            got++;
        }
    }
    if (got != nframes) {
        printf("stream: only %d of %d frames came out\n", got, nframes);
        abort();
    }

    close(sv[0]);
    elms_conn_close(&c);
}

int main(int argc, char *argv[])
{
    unsigned long rounds = (argc > 1) ? strtoul(argv[1], NULL, 10) : 20000;
    uint8_t wire[512];

    if (argc > 2)
        g_state = strtoull(argv[2], NULL, 10);
    if (g_state == 0)
        g_state = 1;
    printf("seed %llu\n", (unsigned long long)g_state);

    for (unsigned long i = 0; i < rounds; i++) {
        if (i % 3 == 2) {
            stream_round();
            continue;
        }

        int sv[2];
        if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0, sv) != 0) {
            perror("socketpair");
            return 2;
        }

        elms_conn_t c;
        if (elms_conn_init(&c, sv[1], 1024, 4096) != 0)
            abort();

        size_t len = 1 + rnd() % 128;
        if (i % 3 == 0) {
            for (size_t k = 0; k < len; k++)
                wire[k] = (uint8_t)rnd();
        } else {
            wire[0] = ELMS_PROTO_MAGIC;
            wire[1] = ELMS_PROTO_VERSION;
            wire[2] = (uint8_t)(1 + rnd() % ELMS_MSG_TYPE_MAX);
            wire[3] = 0;
            for (size_t k = 4; k < len; k++)
                wire[k] = (uint8_t)rnd();
        }

        size_t off = 0;
        int done = 0;
        while (off < len && !done) {
            size_t chunk = 1 + rnd() % 17;
            if (chunk > len - off)
                chunk = len - off;
            if (write(sv[0], wire + off, chunk) != (ssize_t)chunk)
                abort();
            off += chunk;

            int fr = elms_conn_fill(&c);
            if (fr != ELMS_CONN_OK)
                break;

            for (;;) {
                elms_msg_t m;
                int dr = elms_conn_next(&c, &m);
                if (dr == ELMS_PROTO_OK)
                    continue;
                if (dr == ELMS_PROTO_NEED_MORE)
                    break;
                done = 1;
                break;
            }
        }

        close(sv[0]);
        elms_conn_close(&c);
    }

    printf("%lu rounds: no crash\n", rounds);
    return 0;
}
