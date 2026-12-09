#ifndef ELMS_HIST_H
#define ELMS_HIST_H
#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint32_t ts;                    /* epoch seconds */
    uint16_t cpu_x10, mem_x10;      /* 0.1 percent */
    int16_t  temp_x10;              /* 0.1 C, INT16_MIN = unsupported */
    uint16_t load_x100;             /* 1-minute load x 100 */
    uint16_t disk_x10;              /* first mount, 0.1 percent */
    uint32_t rx_bps, tx_bps;
} elms_hsample_t;

typedef enum { ELMS_HM_CPU = 1, ELMS_HM_MEM, ELMS_HM_TEMP, ELMS_HM_LOAD,
               ELMS_HM_DISK, ELMS_HM_RX, ELMS_HM_TX } elms_hmetric_t;
typedef struct { uint32_t ts; double v; } elms_hpoint_t;
typedef struct { size_t in_range; double min, max, avg; int truncated_range; } elms_hstats_t;
typedef struct elms_hist elms_hist_t;

elms_hist_t *elms_hist_create(size_t capacity);        /* 600..86400, else NULL */
void   elms_hist_destroy(elms_hist_t *h);              /* NULL safe */
void   elms_hist_push(elms_hist_t *h, const elms_hsample_t *s);
size_t elms_hist_count(const elms_hist_t *h);
int    elms_hist_metric_from_name(const char *name, elms_hmetric_t *m);
const char *elms_hist_metric_unit(elms_hmetric_t m);
/* out must hold max_points entries. Returns points written, or -1 on bad arguments. */
int    elms_hist_query(const elms_hist_t *h, elms_hmetric_t m, uint32_t now_ts, uint32_t last_s,
                       int max_points, elms_hpoint_t *out, elms_hstats_t *st);
#endif
