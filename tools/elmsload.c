#define _GNU_SOURCE
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "elms_link.h"

static int cmp_d(const void *a, const void *b) { double x = *(const double *)a, y = *(const double *)b; return (x > y) - (x < y); }
static double pct(double *v, size_t n, double p) {
    if (n == 0) return 0.0;
    qsort(v, n, sizeof(*v), cmp_d);
    size_t k = (size_t)ceil(p / 100.0 * (double)n);
    return v[(k < 1 ? 1 : k) - 1];
}
static int selftest(void) {
    double a[] = {42.0}, b[] = {10.0, 20.0}, c[100];
    for (int i = 0; i < 100; i++) c[i] = (double)(i + 1);
    if (fabs(pct(a, 1, 95) - 42.0) > 1e-6 || fabs(pct(b, 2, 50) - 10.0) > 1e-6) return 1;
    if (fabs(pct(c, 100, 95) - 95.0) > 1e-6 || fabs(pct(c, 100, 99) - 99.0) > 1e-6) return 1;
    printf("elmsload selftest: ok\n"); return 0;
}
int main(int argc, char *argv[]) {
    if (argc == 2 && strcmp(argv[1], "--selftest") == 0) return selftest();
    const char *ip = "127.0.0.1"; int port = 5555, count = 100;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--ip") == 0 && i + 1 < argc) ip = argv[++i];
        else if (strcmp(argv[i], "--port") == 0 && i + 1 < argc) port = atoi(argv[++i]);
        else if (strcmp(argv[i], "--count") == 0 && i + 1 < argc) count = atoi(argv[++i]);
    }
    elms_link_cfg_t cfg = { .ip = ip, .port = port, .request_timeout_ms = 5000, .auth_token = getenv("ELMS_TOKEN"),
                            .ca_file = getenv("ELMS_CA"), .cert_file = getenv("ELMS_CERT"), .key_file = getenv("ELMS_KEY") };
    cfg.tls_enabled = (cfg.ca_file || cfg.cert_file || cfg.key_file);
    elms_link_t *l = elms_link_create(&cfg);
    int retry = 0;
    if (!l || elms_link_ensure(l, &retry) != ELMS_LINK_OK) { fprintf(stderr, "connect failed\n"); return 2; }
    double *lat = calloc((size_t)count, sizeof(double)); int ok = 0; uint8_t buf[65536]; uint32_t rlen = 0;
    for (int i = 0; i < count; i++) {
        struct timespec t0, t1; clock_gettime(CLOCK_MONOTONIC, &t0);
        int rc = elms_link_request(l, ELMS_MSG_GET_SYSINFO, NULL, 0, buf, sizeof(buf), &rlen);
        clock_gettime(CLOCK_MONOTONIC, &t1);
        if (rc == ELMS_LINK_OK) lat[ok++] = (t1.tv_sec - t0.tv_sec) * 1000.0 + (t1.tv_nsec - t0.tv_nsec) / 1e6;
    }
    printf("count=%d ok=%d p50=%.2fms p95=%.2fms p99=%.2fms\n", count, ok, pct(lat, ok, 50), pct(lat, ok, 95), pct(lat, ok, 99));
    free(lat); elms_link_destroy(l); return ok > 0 ? 0 : 3;
}
