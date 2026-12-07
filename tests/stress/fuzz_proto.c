#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "elms_proto.h"

static uint64_t g_state = 1;

static uint32_t rnd(void)               /* xorshift64*: fast, repeatable */
{
    g_state ^= g_state >> 12;
    g_state ^= g_state << 25;
    g_state ^= g_state >> 27;
    return (uint32_t)((g_state * 0x2545F4914F6CDD1DULL) >> 32);
}

/* Decode a copy that is EXACTLY len bytes on the heap, so AddressSanitizer
 * flags any read past the end. Also checks the promises of the API. */
static int try_decode(const uint8_t *src, size_t len, size_t max_payload)
{
    uint8_t *copy = malloc(len ? len : 1);
    if (copy == NULL)
        abort();
    if (len != 0)
        memcpy(copy, src, len);

    elms_msg_t m;
    size_t used = 7;
    int r = elms_proto_decode(copy, len, max_payload, &m, &used);

    if (r == ELMS_PROTO_OK) {
        if (used > len || used < ELMS_PROTO_OVERHEAD ||
            m.payload_len > max_payload ||
            m.payload < copy || m.payload + m.payload_len > copy + len) {
            printf("INVARIANT BROKEN on an accepted frame (len %zu)\n", len);
            abort();
        }
    } else if (used != 0) {
        printf("INVARIANT BROKEN: consumed %zu on result %d\n", used, r);
        abort();
    }

    free(copy);
    return r;
}

static size_t make_valid(uint8_t *out, size_t cap)
{
    uint8_t payload[200];
    uint32_t plen = rnd() % 201;

    for (uint32_t i = 0; i < plen; i++)
        payload[i] = (uint8_t)rnd();

    int n = elms_proto_encode(out, cap, (uint8_t)(1 + rnd() % ELMS_MSG_TYPE_MAX),
                              (uint8_t)(rnd() & ELMS_FLAG_KNOWN_MASK), rnd(),
                              payload, plen);
    return (n > 0) ? (size_t)n : 0;
}

int main(int argc, char *argv[])
{
    unsigned long iters = (argc > 1) ? strtoul(argv[1], NULL, 10) : 100000;
    if (argc > 2)
        g_state = strtoull(argv[2], NULL, 10);
    if (g_state == 0)
        g_state = 1;                    /* xorshift must not start at 0 */

    static unsigned long counts[3][9];  /* [mode][result + 7] */
    uint8_t buf[512];

    for (unsigned long i = 0; i < iters; i++) {
        int mode = (int)(i % 3);
        size_t len = 0;

        if (mode == 0) {                                /* pure noise */
            len = rnd() % 64;
            for (size_t k = 0; k < len; k++)
                buf[k] = (uint8_t)rnd();
        } else if (mode == 1) {                         /* damaged valid frame */
            len = make_valid(buf, sizeof(buf));
            if (len == 0)
                continue;
            unsigned muts = 1 + rnd() % 3;
            for (unsigned k = 0; k < muts; k++)
                buf[rnd() % len] = (uint8_t)rnd();
            if (rnd() % 4 == 0)
                len = rnd() % (len + 1);                /* sometimes cut short */
        } else {                                        /* good start, random rest */
            buf[0] = ELMS_PROTO_MAGIC;
            buf[1] = ELMS_PROTO_VERSION;
            buf[2] = (uint8_t)(1 + rnd() % ELMS_MSG_TYPE_MAX);
            buf[3] = 0;
            len = 4 + rnd() % 40;
            for (size_t k = 4; k < len; k++)
                buf[k] = (uint8_t)rnd();
        }

        int r = try_decode(buf, len, 1024);
        counts[mode][r + 7]++;
    }

    static const char *mode_name[3] = {
        "pure noise", "damaged valid frame", "good start + random rest"
    };
    for (int m = 0; m < 3; m++) {
        printf("\nmode %d: %s\n", m, mode_name[m]);
        for (int idx = 0; idx < 9; idx++)
            if (counts[m][idx] != 0)
                printf("  %-18s %8lu\n", elms_proto_strerror(idx - 7),
                       counts[m][idx]);
    }
    printf("\n%lu inputs: no crash, no invariant broken\n", iters);
    return 0;
}
