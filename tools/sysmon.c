#include <math.h>
#include <stdio.h>
#include <unistd.h>

#include "elms_system.h"

int main(void)
{
    if (elms_sys_init() != 0) {
        fprintf(stderr, "elms_sys_init failed\n");
        return 1;
    }

    for (int i = 0; i < 5; i++) {
        sleep(1);

        elms_sys_snapshot_t s;
        if (elms_sys_sample(&s) != 0) {
            fprintf(stderr, "elms_sys_sample failed\n");
            return 1;
        }

        printf("CPU %5.1f%%  MEM %5.1f%%  load %.2f %.2f %.2f  up %llus  ",
               s.cpu_percent, s.mem_percent,
               s.load1, s.load5, s.load15,
               (unsigned long long)s.uptime_sec);

        if (isnan(s.temp_c))
            printf("temp n/a\n");
        else
            printf("temp %.1fC\n", s.temp_c);
    }

    elms_disk_t d;
    if (elms_sys_disk_usage("/", &d) == 0)
        printf("Disk /: %.1f%% used of %.1f GB\n", d.used_percent,
               (double)d.total_bytes / (1024.0 * 1024.0 * 1024.0));
    else
        fprintf(stderr, "disk query failed\n");

    return 0;
}