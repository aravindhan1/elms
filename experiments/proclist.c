#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef struct {
    int           pid;
    int           ppid;
    char          state;
    char          name[32];
    unsigned long ticks;       /* utime + stime */
    unsigned long rss_kb;
} proc_info_t;

static int read_proc(int pid, proc_info_t *out)
{
    char path[64], buf[1024];

    snprintf(path, sizeof(path), "/proc/%d/stat", pid);
    FILE *fp = fopen(path, "r");
    if (fp == NULL)
        return -1;                         /* the process may be gone */

    size_t n = fread(buf, 1, sizeof(buf) - 1, fp);
    fclose(fp);
    if (n == 0)
        return -1;
    buf[n] = '\0';

    char *lp = strchr(buf, '(');           /* first '(' */
    char *rp = strrchr(buf, ')');          /* LAST ')' */
    if (lp == NULL || rp == NULL || rp < lp)
        return -1;

    size_t nlen = (size_t)(rp - lp - 1);
    if (nlen >= sizeof(out->name))
        nlen = sizeof(out->name) - 1;
    memcpy(out->name, lp + 1, nlen);
    out->name[nlen] = '\0';

    unsigned long ut, st;
    if (sscanf(rp + 2,
               "%c %d %*s %*s %*s %*s %*s %*s %*s %*s %*s %lu %lu",
               &out->state, &out->ppid, &ut, &st) != 4)
        return -1;

    out->pid   = pid;
    out->ticks = ut + st;

    /* Memory: second field of statm = resident pages. */
    out->rss_kb = 0;
    snprintf(path, sizeof(path), "/proc/%d/statm", pid);
    fp = fopen(path, "r");
    if (fp != NULL) {
        unsigned long pages;
        if (fscanf(fp, "%*s %lu", &pages) == 1)
            out->rss_kb = pages * (unsigned long)sysconf(_SC_PAGESIZE) / 1024;
        fclose(fp);
    }
    return 0;
}

static int all_digits(const char *s)
{
    if (*s == '\0')
        return 0;
    for (; *s != '\0'; s++)
        if (*s < '0' || *s > '9')
            return 0;
    return 1;
}

int main(int argc, char *argv[])
{
    const char *filter = (argc > 1) ? argv[1] : NULL;
    long hz = sysconf(_SC_CLK_TCK);

    DIR *d = opendir("/proc");
    if (d == NULL) {
        perror("opendir /proc");
        return 1;
    }

    printf("%7s %7s %s %-16s %10s %10s\n",
           "PID", "PPID", "S", "NAME", "RSS(KB)", "CPU(s)");

    int shown = 0;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (!all_digits(de->d_name))
            continue;                      /* skip non-process entries */

        proc_info_t p;
        if (read_proc(atoi(de->d_name), &p) != 0)
            continue;                      /* vanished while we looked */

        if (filter != NULL && strstr(p.name, filter) == NULL)
            continue;

        printf("%7d %7d %c %-16s %10lu %10.2f\n",
               p.pid, p.ppid, p.state, p.name, p.rss_kb,
               (double)p.ticks / (double)hz);
        shown++;
    }
    closedir(d);

    printf("\n%d processes shown\n", shown);
    return 0;
}