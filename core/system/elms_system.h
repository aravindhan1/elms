#ifndef ELMS_SYSTEM_H
#define ELMS_SYSTEM_H

#include <stdint.h>

typedef struct {
    double   cpu_percent;   /* usage since the previous sample */
    double   mem_percent;
    uint64_t uptime_sec;
    double   load1, load5, load15;
    double   temp_c;        /* NAN if unsupported */
} elms_sys_snapshot_t;

typedef struct {
    uint64_t total_bytes;
    uint64_t used_bytes;
    double   used_percent;
} elms_disk_t;

/* All functions return 0 on success, -1 on error. */
int elms_sys_init(void);
int elms_sys_sample(elms_sys_snapshot_t *out);
int elms_sys_disk_usage(const char *mount, elms_disk_t *out);

#endif /* ELMS_SYSTEM_H */