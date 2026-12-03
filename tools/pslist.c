#include <stdio.h>
#include <string.h>

#include "elms_process.h"

int main(int argc, char *argv[])
{
    const char *filter = (argc > 1) ? argv[1] : NULL;
    static elms_proc_info_t procs[4096];
    size_t count = 0;

    if (elms_proc_list(procs, 4096, &count) != 0) {
        fprintf(stderr, "elms_proc_list failed\n");
        return 1;
    }

    printf("%7s %7s %s %-16s %10s %10s\n",
           "PID", "PPID", "S", "NAME", "RSS(KB)", "CPU(s)");

    size_t shown = 0;
    for (size_t i = 0; i < count; i++) {
        if (filter != NULL && strstr(procs[i].name, filter) == NULL)
            continue;

        printf("%7d %7d %c %-16s %10lu %10.2f\n",
               procs[i].pid, procs[i].ppid, procs[i].state,
               procs[i].name, procs[i].rss_kb, procs[i].cpu_seconds);
        shown++;
    }

    printf("\n%zu processes shown\n", shown);
    return 0;
}