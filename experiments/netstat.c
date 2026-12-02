#include <stdio.h>
#include <string.h>

/* Read one unsigned number from /sys/class/net/<ifname>/<file>. */
static int read_net_u64(const char *ifname, const char *file,
                        unsigned long long *out)
{
    char path[256];
    snprintf(path, sizeof(path), "/sys/class/net/%s/%s", ifname, file);

    FILE *fp = fopen(path, "r");
    if (fp == NULL)
        return -1;

    int n = fscanf(fp, "%llu", out);
    fclose(fp);
    return (n == 1) ? 0 : -1;
}

/* Read a short text value such as "up" from /sys/class/net/<ifname>/<file>. */
static int read_net_str(const char *ifname, const char *file,
                        char *buf, size_t len)
{
    char path[256];
    snprintf(path, sizeof(path), "/sys/class/net/%s/%s", ifname, file);

    FILE *fp = fopen(path, "r");
    if (fp == NULL)
        return -1;

    if (fgets(buf, (int)len, fp) == NULL) {
        fclose(fp);
        return -1;
    }
    fclose(fp);

    buf[strcspn(buf, "\n")] = '\0';   /* remove the trailing newline */
    return 0;
}

int main(int argc, char *argv[])
{
    if (argc < 2) {
        fprintf(stderr, "usage: %s <interface>\n", argv[0]);
        return 1;
    }
    const char *ifname = argv[1];

    char state[32], mac[32];
    unsigned long long rx, tx;

    if (read_net_str(ifname, "operstate", state, sizeof(state)) != 0) {
        fprintf(stderr, "cannot read state of '%s' (wrong name?)\n", ifname);
        return 1;
    }
    if (read_net_str(ifname, "address", mac, sizeof(mac)) != 0 ||
        read_net_u64(ifname, "statistics/rx_bytes", &rx) != 0 ||
        read_net_u64(ifname, "statistics/tx_bytes", &tx) != 0) {
        fprintf(stderr, "failed to read counters for '%s'\n", ifname);
        return 1;
    }

    printf("Interface: %s\n", ifname);
    printf("State:     %s\n", state);
    printf("MAC:       %s\n", mac);
    printf("RX:        %.2f MB\n", (double)rx / (1024.0 * 1024.0));
    printf("TX:        %.2f MB\n", (double)tx / (1024.0 * 1024.0));
    return 0;
}