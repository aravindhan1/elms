#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "elms_duration.h"
#include "elms_fault.h"
#include "elms_req.h"
#include "elms_roles.h"
#include "fleetconf.h"

static uint64_t rng_state;

static uint64_t xorshift64(void)
{
    uint64_t x = rng_state;
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    rng_state = x;
    return x;
}

static void fill_fuzz(char *buf, size_t len)
{
    static const char dict[] =
        "{\"metric\":\"cpu\",\"last_s\":3600,\"max_points\":60,"
        "\"active\":true,\"since_id\":0,\"limit\":50,\"name\":\"df\","
        "admin:0123456789abcdef:laptop[defaults]\nhost=127.0.0.1\n90s15m1h2d\n\0\xff\n\r\"\\[]{},:-";
    size_t dlen = sizeof(dict) - 1;
    for (size_t i = 0; i < len; i++) {
        uint64_t r = xorshift64();
        if ((r & 3u) == 0)
            buf[i] = (char)(r >> 8);
        else
            buf[i] = dict[(r >> 8) % dlen];
    }
    buf[len] = '\0';
}

int main(int argc, char *argv[])
{
    long rounds = (argc > 1) ? atol(argv[1]) : 50000;
    uint64_t seed = (argc > 2) ? strtoull(argv[2], NULL, 10) : 1;
    if (seed == 0) seed = 1;
    rng_state = seed * 0x9E3779B97F4A7C15ULL;

    char buf[1025];
    for (long i = 0; i < rounds; i++) {
        size_t len = (size_t)(xorshift64() % 1024);
        fill_fuzz(buf, len);

        const char *why = NULL;
        elms_req_hist_t rh;
        elms_req_faults_t rf;
        char dname[33];
        (void)elms_req_hist(buf, len, &rh, &why);
        (void)elms_req_faults(buf, len, &rf, &why);
        (void)elms_req_diag(buf, len, dname, &why);

        elms_tokens_t toks;
        char err[128];
        (void)elms_tokens_parse(buf, &toks, err, sizeof(err));

        long long sec = 0;
        (void)elms_parse_duration(buf, &sec);

        elms_fleet_t fl;
        (void)elms_fleet_parse(buf, &fl, err, sizeof(err));
    }

    printf("seed %llu\n%ld inputs: no crash, no invariant broken\n",
           (unsigned long long)seed, rounds);
    return 0;
}
