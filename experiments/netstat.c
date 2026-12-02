#include <stdio.h>
#include <string.h>
#include <unistd.h>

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
    unsigned long long rx1, tx1, rx2, tx2;

    if (read_net_str(ifname, "operstate", state, sizeof(state)) != 0) {
        fprintf(stderr, "cannot read state of '%s' (wrong name?)\n", ifname);
        return 1;
    }
    if (read_net_str(ifname, "address", mac, sizeof(mac)) != 0 ||
        read_net_u64(ifname, "statistics/rx_bytes", &rx1) != 0 ||
        read_net_u64(ifname, "statistics/tx_bytes", &tx1) != 0) {
        fprintf(stderr, "failed to read counters for '%s'\n", ifname);
        return 1;
    }

    sleep(1);

    if (read_net_u64(ifname, "statistics/rx_bytes", &rx2) != 0 ||
        read_net_u64(ifname, "statistics/tx_bytes", &tx2) != 0) {
        fprintf(stderr, "failed to read second counters for '%s'\n", ifname);
        return 1;
    }

    double rx_kbps = (double)(rx2 - rx1) / 1024.0;
    double tx_kbps = (double)(tx2 - tx1) / 1024.0;

    printf("Interface: %s\n", ifname);
    printf("State:     %s\n", state);
    printf("MAC:       %s\n", mac);
    printf("RX Total:  %.2f MB  (Speed: %.2f KB/s)\n",
           (double)rx2 / (1024.0 * 1024.0), rx_kbps);
    printf("TX Total:  %.2f MB  (Speed: %.2f KB/s)\n",
           (double)tx2 / (1024.0 * 1024.0), tx_kbps);
    return 0;
}