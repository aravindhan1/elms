#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "elms_json.h"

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
    unsigned long rounds = (argc > 1) ? strtoul(argv[1], NULL, 10) : 100000;
    if (argc > 2)
        g_state = strtoull(argv[2], NULL, 10);
    if (g_state == 0)
        g_state = 1;
    printf("seed %llu\n", (unsigned long long)g_state);

    static const char *seed_docs[] = {
        "{\"device_id\":\"RPI-001\",\"uptime_s\":42,\"ok\":true,\"temp_c\":null}",
        "{\"processes\":[{\"pid\":1,\"name\":\"systemd\",\"rss_kb\":4096,\"cpu_s\":1.25}]}",
        "[1,-2,0,3.14e-2,\"a\\nb\\u00e9\",[true,false,null],{\"nested\":{\"k\":\"v\"}}]"
    };
    char buf[512];
    elms_jtok_t toks[64];

    for (unsigned long i = 0; i < rounds; i++) {
        size_t len;
        if (i % 3 == 0) {
            len = rnd() % 256;
            for (size_t k = 0; k < len; k++)
                buf[k] = (char)(rnd() & 0xFF);
        } else {
            const char *base = seed_docs[i % 3];
            len = strlen(base);
            memcpy(buf, base, len);
            if (i % 3 == 1 && len > 0) {
                int flips = 1 + (int)(rnd() % 4);
                for (int f = 0; f < flips; f++)
                    buf[rnd() % len] ^= (char)(1u << (rnd() % 8));
            } else if (len > 1) {
                len = 1 + (rnd() % (len - 1));
            }
        }

        int n = elms_json_parse(buf, len, toks, 64);
        if (n > 0) {
            if (toks[0].next != n || toks[0].start < 0 || toks[0].end > (int)len)
                abort();
            for (int k = 0; k < n; k++) {
                if (toks[k].type == ELMS_JT_STR) {
                    char out[128];
                    (void)elms_json_str(buf, toks, k, out, sizeof(out));
                } else if (toks[k].type == ELMS_JT_NUM) {
                    long long iv;
                    double dv;
                    (void)elms_json_int(buf, toks, k, &iv);
                    (void)elms_json_dbl(buf, toks, k, &dv);
                }
            }
        }
    }

    printf("%lu inputs: no crash, no invariant broken\n", rounds);
    return 0;
}
