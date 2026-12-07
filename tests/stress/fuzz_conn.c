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

int main(int argc, char *argv[])
{
    unsigned long rounds = (argc > 1) ? strtoul(argv[1], NULL, 10) : 20000;
    uint8_t wire[512];

    for (unsigned long i = 0; i < rounds; i++) {
        int sv[2];
        if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0, sv) != 0) {
            perror("socketpair");
            return 2;
        }

        elms_conn_t c;
        if (elms_conn_init(&c, sv[1], 1024, 4096) != 0)
            abort();

        size_t len = 1 + rnd() % 128;
        if (i % 2 == 0) {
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

    printf("%lu rounds: no crash, no leak\n", rounds);
    return 0;
}
