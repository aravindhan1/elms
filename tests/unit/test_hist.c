#include "t.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "elms_hist.h"

static elms_hsample_t S(uint32_t ts, int cpu10)
{
    elms_hsample_t s; memset(&s, 0, sizeof s);
    s.ts = ts; s.cpu_x10 = (uint16_t)cpu10; s.temp_x10 = INT16_MIN;
    return s;
}

int main(void)
{
    CHECK(elms_hist_create(599) == NULL);
    CHECK(elms_hist_create(86401) == NULL);
    elms_hist_destroy(NULL);
    elms_hist_t *h = elms_hist_create(600);
    elms_hpoint_t out[600]; elms_hstats_t st;
    CHECK(elms_hist_query(h, ELMS_HM_CPU, 1000, 60, 10, out, &st) == 0);
    CHECK(st.truncated_range == 1 && st.in_range == 0);
    CHECK(elms_hist_query(h, ELMS_HM_CPU, 1000, 0, 10, out, &st) == -1);
    CHECK(elms_hist_query(h, ELMS_HM_CPU, 1000, 60, 0, out, &st) == -1);
    CHECK(elms_hist_query(NULL, ELMS_HM_CPU, 1000, 60, 10, out, &st) == -1);

    elms_hsample_t a = S(1000, 100);
    elms_hist_push(h, &a);
    CHECK(elms_hist_count(h) == 1);
    CHECK(elms_hist_query(h, ELMS_HM_CPU, 1000, 10, 10, out, &st) == 1);
    CHECK(fabs(out[0].v - 10.0) < 1e-9 && st.in_range == 1);

    for (uint32_t t = 1001; t < 1000 + 605; t++) { elms_hsample_t s = S(t, (int)(t % 100) * 10); elms_hist_push(h, &s); }
    CHECK(elms_hist_count(h) == 600);
    int n = elms_hist_query(h, ELMS_HM_CPU, 1604, 100, 10, out, &st);
    CHECK(n > 0 && n <= 10);
    CHECK(st.in_range == 101);
    CHECK(st.min <= st.avg && st.avg <= st.max);
    CHECK(st.truncated_range == 0);
    n = elms_hist_query(h, ELMS_HM_CPU, 1604, 86400, 600, out, &st);
    CHECK(st.truncated_range == 1 && n <= 600);
    CHECK(elms_hist_query(h, ELMS_HM_CPU, 5000, 60, 10, out, &st) == 0);

    srand(7);
    for (int i = 0; i < 100; i++) {
        uint32_t last = 10 + (uint32_t)(rand() % 600); int mp = 10 + rand() % 590;
        int k = elms_hist_query(h, ELMS_HM_CPU, 1604, last, mp, out, &st);
        CHECK(k >= 0 && k <= mp);
    }

    elms_hist_t *g = elms_hist_create(600);
    for (uint32_t t = 0; t < 10; t++) {
        elms_hsample_t s = S(100 + t, 0);
        s.temp_x10 = (t % 2) ? 400 : INT16_MIN; s.rx_bps = 1000 * t;
        elms_hist_push(g, &s);
    }
    CHECK(elms_hist_query(g, ELMS_HM_TEMP, 109, 20, 20, out, &st) > 0);
    CHECK(st.in_range == 5 && fabs(st.min - 40.0) < 1e-9 && fabs(st.avg - 40.0) < 1e-9);
    CHECK(elms_hist_query(g, ELMS_HM_RX, 109, 20, 20, out, &st) > 0 && st.max == 9000 && st.min == 0);
    elms_hmetric_t m;
    CHECK(elms_hist_metric_from_name("cpu", &m) == 0 && m == ELMS_HM_CPU);
    CHECK(elms_hist_metric_from_name("tx", &m) == 0 && m == ELMS_HM_TX);
    CHECK(elms_hist_metric_from_name("CPU", &m) == -1 && elms_hist_metric_from_name(NULL, &m) == -1);
    CHECK(strcmp(elms_hist_metric_unit(ELMS_HM_TEMP), "celsius") == 0);
    elms_hist_destroy(h); elms_hist_destroy(g);
    T_DONE("test_hist");
}
