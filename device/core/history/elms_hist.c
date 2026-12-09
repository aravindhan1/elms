#include "elms_hist.h"
#include <stdlib.h>
#include <string.h>

struct elms_hist { elms_hsample_t *buf; size_t cap, head, count; };

elms_hist_t *elms_hist_create(size_t capacity)
{
    if (capacity < 600 || capacity > 86400) return NULL;
    elms_hist_t *h = calloc(1, sizeof *h);
    if (!h) return NULL;
    h->buf = calloc(capacity, sizeof *h->buf);
    if (!h->buf) { free(h); return NULL; }
    h->cap = capacity;
    return h;
}

void elms_hist_destroy(elms_hist_t *h)
{
    if (!h) return;
    free(h->buf);
    free(h);
}

void elms_hist_push(elms_hist_t *h, const elms_hsample_t *s)
{
    if (!h || !s) return;
    h->buf[h->head] = *s;
    h->head = (h->head + 1) % h->cap;
    if (h->count < h->cap) h->count++;
}

size_t elms_hist_count(const elms_hist_t *h) { return h ? h->count : 0; }

int elms_hist_metric_from_name(const char *n, elms_hmetric_t *m)
{
    static const struct { const char *n; elms_hmetric_t m; } t[] = {
        {"cpu", ELMS_HM_CPU}, {"mem", ELMS_HM_MEM}, {"temp", ELMS_HM_TEMP}, {"load", ELMS_HM_LOAD},
        {"disk", ELMS_HM_DISK}, {"rx", ELMS_HM_RX}, {"tx", ELMS_HM_TX} };
    if (!n || !m) return -1;
    for (size_t i = 0; i < sizeof t / sizeof t[0]; i++)
        if (strcmp(n, t[i].n) == 0) { *m = t[i].m; return 0; }
    return -1;
}

const char *elms_hist_metric_unit(elms_hmetric_t m)
{
    switch (m) {
    case ELMS_HM_CPU: case ELMS_HM_MEM: case ELMS_HM_DISK: return "percent";
    case ELMS_HM_TEMP: return "celsius";
    case ELMS_HM_LOAD: return "number";
    case ELMS_HM_RX: case ELMS_HM_TX: return "bytes_per_s";
    }
    return "";
}

static int value_of(const elms_hsample_t *s, elms_hmetric_t m, double *v)
{
    switch (m) {
    case ELMS_HM_CPU:  *v = s->cpu_x10 / 10.0; return 1;
    case ELMS_HM_MEM:  *v = s->mem_x10 / 10.0; return 1;
    case ELMS_HM_TEMP: if (s->temp_x10 == INT16_MIN) return 0; *v = s->temp_x10 / 10.0; return 1;
    case ELMS_HM_LOAD: *v = s->load_x100 / 100.0; return 1;
    case ELMS_HM_DISK: *v = s->disk_x10 / 10.0; return 1;
    case ELMS_HM_RX:   *v = s->rx_bps; return 1;
    case ELMS_HM_TX:   *v = s->tx_bps; return 1;
    }
    return 0;
}

int elms_hist_query(const elms_hist_t *h, elms_hmetric_t m, uint32_t now_ts, uint32_t last_s,
                    int max_points, elms_hpoint_t *out, elms_hstats_t *st)
{
    if (!h || !out || !st || last_s == 0 || max_points < 1 || m < ELMS_HM_CPU || m > ELMS_HM_TX) return -1;
    memset(st, 0, sizeof *st);
    uint32_t start = now_ts > last_s ? now_ts - last_s : 0;
    uint64_t width = ((uint64_t)last_s + 1 + (uint64_t)max_points - 1) / (uint64_t)max_points;
    size_t first = (h->head + h->cap - h->count) % h->cap;
    st->truncated_range = (h->count == 0 || h->buf[first].ts > start) ? 1 : 0;

    int np = 0, bcnt = 0;
    uint64_t cur = 0;
    double bsum = 0, sum = 0;
    for (size_t i = 0; i < h->count; i++) {
        const elms_hsample_t *s = &h->buf[(first + i) % h->cap];
        double v;
        if (s->ts < start || s->ts > now_ts || !value_of(s, m, &v)) continue;
        if (st->in_range == 0 || v < st->min) st->min = v;
        if (st->in_range == 0 || v > st->max) st->max = v;
        st->in_range++; sum += v;
        uint64_t b = (uint64_t)(s->ts - start) / width;
        if (bcnt > 0 && b != cur) {
            out[np].ts = (uint32_t)(start + cur * width); out[np].v = bsum / bcnt; np++;
            bcnt = 0; bsum = 0;
        }
        cur = b; bsum += v; bcnt++;
    }
    if (bcnt > 0) { out[np].ts = (uint32_t)(start + cur * width); out[np].v = bsum / bcnt; np++; }
    if (st->in_range) st->avg = sum / (double)st->in_range;
    return np;
}
