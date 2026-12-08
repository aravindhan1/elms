#define _GNU_SOURCE
#include <dirent.h>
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

static uint64_t rs;
static uint32_t rnd(void) { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return (uint32_t)(rs >> 32); }

static const char *DICT[] = {
    ":", "\n", "\r\n", "admin", "viewer", "operator", "#", "{\"metric\":\"cpu\"",
    ",\"last_s\":", "\"name\":\"df\"", "}", "0", "-1", "99999999999", "1e3", "12.5",
    "[defaults]\nhost=127.0.0.1\n", "90s", "15m", "1h", "2d", "\\u0000", "\xff"
};

static size_t mutate(uint8_t *b, size_t n, size_t cap)
{
    size_t dcnt = sizeof(DICT) / sizeof(DICT[0]);
    for (int k = 1 + (int)(rnd() % 4); k > 0; k--) {
        switch (rnd() % 5) {
        case 0: if (n) b[rnd() % n] ^= (uint8_t)(1u << (rnd() % 8)); break;
        case 1: if (n) b[rnd() % n] = (uint8_t)rnd(); break;
        case 2: if (n > 1) n = rnd() % n; break;
        case 3: {
            const char *d = DICT[rnd() % dcnt];
            size_t i = n ? rnd() % n : 0, l = strlen(d);
            if (n + l <= cap) { memmove(b + i + l, b + i, n - i); memcpy(b + i, d, l); n += l; }
            break;
        }
        case 4: if (n) {
            size_t i = rnd() % n, l = 1 + rnd() % (n - i);
            if (n + l <= cap) { memmove(b + i + l, b + i, n - i); n += l; }
            break;
        }
        }
    }
    return n;
}

static void check_no_secret(const char *err)
{
    int hex = 0;
    for (size_t i = 0; err[i]; i++) {
        char c = err[i];
        if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')) {
            if (++hex >= 32) abort();
        } else {
            hex = 0;
        }
    }
}
static void s7_target(int t, const uint8_t *in, size_t n)
{
    uint8_t *h = malloc(n ? n : 1);
    char *z = malloc(n + 1);
    if (!h || !z) abort();
    if (n) memcpy(h, in, n);
    if (n) memcpy(z, in, n);
    z[n] = '\0';

    char err[200] = "";
    const char *why = NULL;

    switch (t) {
    case 0: {
        elms_tokens_t tk;
        if (elms_tokens_parse(z, &tk, err, sizeof(err)) == 0) {
            if (tk.n < 1 || tk.n > ELMS_TOKENS_MAX) abort();
        } else {
            check_no_secret(err);
        }
        break;
    }
    case 1: {
        long long s = -7;
        if (elms_parse_duration(z, &s) == 0) {
            if (s < 1 || s > 2592000) abort();
        } else if (s != -7) {
            abort();
        }
        break;
    }
    case 2: {
        elms_req_hist_t r;
        if (elms_req_hist((char *)h, n, &r, &why) == 0) {
            if (r.last_s < 10 || r.last_s > 86400 || r.max_points < 10 || r.max_points > 600) abort();
        } else if (!why) {
            abort();
        }
        break;
    }
    case 3: {
        elms_req_faults_t r;
        if (elms_req_faults((char *)h, n, &r, &why) == 0) {
            if (r.limit < 1 || r.limit > 100) abort();
        } else if (!why) {
            abort();
        }
        break;
    }
    case 4: {
        char name[33];
        if (elms_req_diag((char *)h, n, name, &why) == 0) {
            size_t l = strlen(name);
            if (l < 1 || l > 32) abort();
        } else if (!why) {
            abort();
        }
        break;
    }
    case 5: {
        char tmp[] = "/tmp/elms_f5_XXXXXX";
        int fd = mkstemp(tmp);
        if (fd >= 0) {
            if (n) (void)write(fd, in, n);
            close(fd);
            elms_faults_t *fl = elms_faults_create(tmp, 64, NULL, NULL);
            if (fl) {
                (void)elms_faults_load(fl, 1700000000u);
                elms_fault_t out[40];
                int cnt = elms_faults_list(fl, 0, 0, 40, out, 40);
                if (cnt > 32) abort();
                elms_faults_destroy(fl);
            }
            unlink(tmp);
        }
        break;
    }
    case 6: {
        elms_fleet_t fl;
        if (elms_fleet_parse(z, &fl, err, sizeof(err)) == 0) {
            if (fl.n_dev < 0 || fl.n_dev > ELMS_FLEET_MAX_DEVICES) abort();
        }
        break;
    }
    }
    free(h);
    free(z);
}

static int run_regress(const char *dir)
{
    for (int t = 0; t < 7; t++) {
        char sub[256];
        snprintf(sub, sizeof(sub), "%s/%d", dir, t);
        DIR *d = opendir(sub);
        if (!d) continue;
        struct dirent *de;
        while ((de = readdir(d)) != NULL) {
            if (de->d_name[0] == '.') continue;
            char fp[512];
            snprintf(fp, sizeof(fp), "%s/%s", sub, de->d_name);
            FILE *f = fopen(fp, "rb");
            if (!f) continue;
            uint8_t buf[8192];
            size_t n = fread(buf, 1, sizeof(buf), f);
            fclose(f);
            s7_target(t, buf, n);
        }
        closedir(d);
    }
    return 0;
}

int main(int argc, char *argv[])
{
    if (argc == 3 && strcmp(argv[1], "--regress") == 0)
        return run_regress(argv[2]);

    static const char *const SEEDS[7] = {
        "admin:0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef:laptop\n",
        "15m",
        "{\"metric\":\"cpu\",\"last_s\":3600,\"max_points\":60}",
        "{\"active\":true,\"since_id\":0,\"limit\":50}",
        "{\"name\":\"uptime\"}",
        "{\"ev\":\"raise\",\"id\":1,\"sev\":2,\"ts\":1700000000,\"key\":\"cpu:\",\"detail\":\"95%\"}\n",
        "[defaults]\nport=5555\n[node1]\nhost=127.0.0.1\n"
    };

    long iters = (argc > 1) ? atol(argv[1]) : 50000;
    uint32_t seed = (argc > 2) ? (uint32_t)strtoul(argv[2], NULL, 10) : 1u;
    rs = seed ? seed : 1u;

    uint8_t buf[1024];
    for (long i = 0; i < iters; i++) {
        int t = (int)(i % 7);
        size_t n = strlen(SEEDS[t]);
        memcpy(buf, SEEDS[t], n);
        n = mutate(buf, n, sizeof(buf));
        s7_target(t, buf, n);
    }
    printf("seed %u\n%ld inputs across 7 targets: no crash, no invariant broken\n", seed, iters);
    return 0;
}
