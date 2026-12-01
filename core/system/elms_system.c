#include "elms_system.h"

#include <math.h>
#include <stdio.h>
#include <sys/statvfs.h>

typedef struct {
    unsigned long long idle;
    unsigned long long total;
} cpu_times_t;

static cpu_times_t g_prev;      /* last CPU reading, private to this file */
static int g_inited = 0;

static int read_cpu_times(cpu_times_t *out)
{
    FILE *fp = fopen("/proc/stat", "r");
    if (fp == NULL)
        return -1;

    char line[256];
    if (fgets(line, sizeof(line), fp) == NULL) {
        fclose(fp);
        return -1;
    }
    fclose(fp);

    unsigned long long user, nice, sys, idle, iowait, irq, softirq, steal;
    if (sscanf(line, "cpu %llu %llu %llu %llu %llu %llu %llu %llu",
               &user, &nice, &sys, &idle, &iowait, &irq, &softirq, &steal) != 8)
        return -1;

    out->idle  = idle + iowait;
    out->total = user + nice + sys + idle + iowait + irq + softirq + steal;
    return 0;
}

static int read_uptime(uint64_t *out)
{
    FILE *fp = fopen("/proc/uptime", "r");
    if (fp == NULL)
        return -1;

    double up, idle;
    int n = fscanf(fp, "%lf %lf", &up, &idle);
    fclose(fp);
    if (n != 2)
        return -1;

    *out = (uint64_t)up;
    return 0;
}

static int read_mem_percent(double *pct)
{
    FILE *fp = fopen("/proc/meminfo", "r");
    if (fp == NULL)
        return -1;

    char line[256];
    unsigned long total = 0, avail = 0;
    int found = 0;

    while (fgets(line, sizeof(line), fp) != NULL) {
        if (sscanf(line, "MemTotal: %lu kB", &total) == 1)
            found |= 1;
        else if (sscanf(line, "MemAvailable: %lu kB", &avail) == 1)
            found |= 2;
    }
    fclose(fp);

    if (found != 3 || total == 0)
        return -1;

    *pct = (double)(total - avail) * 100.0 / (double)total;
    return 0;
}

static int read_loadavg(double *l1, double *l5, double *l15)
{
    FILE *fp = fopen("/proc/loadavg", "r");
    if (fp == NULL)
        return -1;

    int n = fscanf(fp, "%lf %lf %lf", l1, l5, l15);
    fclose(fp);
    return (n == 3) ? 0 : -1;
}

static double read_temp_c(void)
{
    FILE *fp = fopen("/sys/class/thermal/thermal_zone0/temp", "r");
    if (fp == NULL)
        return NAN;

    long milli;
    int n = fscanf(fp, "%ld", &milli);
    fclose(fp);
    if (n != 1)
        return NAN;

    return (double)milli / 1000.0;
}

int elms_sys_init(void)
{
    if (read_cpu_times(&g_prev) != 0)
        return -1;
    g_inited = 1;
    return 0;
}

int elms_sys_sample(elms_sys_snapshot_t *out)
{
    if (out == NULL || !g_inited)
        return -1;

    cpu_times_t now;
    if (read_cpu_times(&now) != 0)
        return -1;

    unsigned long long d_total = now.total - g_prev.total;
    unsigned long long d_idle  = now.idle  - g_prev.idle;
    g_prev = now;

    out->cpu_percent = (d_total == 0)
        ? 0.0
        : (double)(d_total - d_idle) * 100.0 / (double)d_total;

    if (read_mem_percent(&out->mem_percent) != 0)
        return -1;
    if (read_uptime(&out->uptime_sec) != 0)
        return -1;
    if (read_loadavg(&out->load1, &out->load5, &out->load15) != 0)
        return -1;

    out->temp_c = read_temp_c();
    return 0;
}

int elms_sys_disk_usage(const char *mount, elms_disk_t *out)
{
    if (mount == NULL || out == NULL)
        return -1;

    struct statvfs sv;
    if (statvfs(mount, &sv) != 0)
        return -1;

    uint64_t frsize = sv.f_frsize;
    uint64_t used   = (uint64_t)(sv.f_blocks - sv.f_bfree) * frsize;
    uint64_t avail  = (uint64_t)sv.f_bavail * frsize;

    out->total_bytes = (uint64_t)sv.f_blocks * frsize;
    out->used_bytes  = used;
    out->used_percent = (used + avail == 0)
        ? 0.0
        : (double)used * 100.0 / (double)(used + avail);
    return 0;
}