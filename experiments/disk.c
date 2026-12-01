#include <stdio.h>
#include <sys/statvfs.h>

int main(int argc, char *argv[])
{
    const char *path = (argc > 1) ? argv[1] : "/";
    struct statvfs sv;

    if (statvfs(path, &sv) != 0) {
        perror("statvfs");
        return 1;
    }

    unsigned long long frsize = sv.f_frsize;
    unsigned long long total  = sv.f_blocks * frsize;
    unsigned long long used   = (sv.f_blocks - sv.f_bfree) * frsize;
    unsigned long long avail  = sv.f_bavail * frsize;

    double used_pct = (double)used * 100.0 / (double)(used + avail);

    printf("Mount:  %s\n", path);
    printf("Total:  %.1f GB\n", (double)total / (1024.0 * 1024.0 * 1024.0));
    printf("Used:   %.1f GB (%.1f %%)\n",
           (double)used / (1024.0 * 1024.0 * 1024.0), used_pct);
    return 0;
}