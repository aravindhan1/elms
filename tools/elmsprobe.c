#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "elms_link.h"

static void on_event(const elms_msg_t *m, void *arg)
{
    (void)arg;
    printf("EVENT: %.*s\n", (int)m->payload_len, (const char *)m->payload);
    fflush(stdout);
}

static int connect_retry(elms_link_t *l, int total_ms)
{
    long long end = elms_now_ms() + total_ms;

    for (;;) {
        int retry = 0;
        int rc = elms_link_ensure(l, &retry);

        if (rc == ELMS_LINK_OK)
            return 0;
        if (elms_now_ms() + retry > end)
            return -1;
        fprintf(stderr, "not connected, retrying in %d ms\n", retry);
        usleep((useconds_t)retry * 1000);
    }
}

static void print_stats(elms_link_t *l)
{
    elms_link_stats_t st;

    elms_link_stats(l, &st);
    printf("requests %u, events %u, pings %u, pongs %u, stale %u, connects %u\n",
           st.requests, st.events, st.pings_sent, st.pongs_received,
           st.stale_replies, st.connects);
}

int main(int argc, char *argv[])
{
    if (argc < 4) {
        fprintf(stderr,
                "usage: %s <ip> <port> ping [count]\n"
                "       %s <ip> <port> echo <text>\n"
                "       %s <ip> <port> watch [seconds]\n",
                argv[0], argv[0], argv[0]);
        return 1;
    }

    elms_link_cfg_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.ip = argv[1];
    cfg.port = atoi(argv[2]);
    cfg.on_event = on_event;

    elms_link_t *l = elms_link_create(&cfg);
    if (l == NULL) {
        fprintf(stderr, "bad address or port\n");
        return 1;
    }
    setvbuf(stdout, NULL, _IOLBF, 0);

    const char *mode = argv[3];
    uint8_t buf[4096];
    uint32_t n = 0;

    if (connect_retry(l, 10000) != 0) {
        fprintf(stderr, "could not connect\n");
        elms_link_destroy(l);
        return 1;
    }

    if (strcmp(mode, "ping") == 0) {
        int count = (argc > 4) ? atoi(argv[4]) : 10;

        for (int i = 1; i <= count; i++) {
            if (!elms_link_connected(l)) {
                if (connect_retry(l, 30000) != 0)
                    break;
                printf("reconnected\n");
            }

            long long t0 = elms_now_ms();
            int rc = elms_link_request(l, ELMS_MSG_PING, "ping", 4,
                                       buf, sizeof(buf), &n);
            if (rc == ELMS_LINK_OK)
                printf("seq %d: %lld ms\n", i, elms_now_ms() - t0);
            else
                printf("seq %d: %s\n", i, elms_link_strerror(rc));
            usleep(200000);
        }
    } else if (strcmp(mode, "echo") == 0 && argc > 4) {
        int rc = elms_link_request(l, ELMS_MSG_GET_SYSINFO, argv[4],
                                   (uint32_t)strlen(argv[4]), buf, sizeof(buf), &n);
        if (rc == ELMS_LINK_OK || rc == ELMS_LINK_REMOTE)
            printf("%s: %.*s\n", elms_link_strerror(rc), (int)n, (char *)buf);
        else
            printf("%s\n", elms_link_strerror(rc));
    } else if (strcmp(mode, "watch") == 0) {
        int secs = (argc > 4) ? atoi(argv[4]) : 30;
        long long end = elms_now_ms() + secs * 1000LL;

        while (elms_now_ms() < end) {
            long long left = end - elms_now_ms();
            int rc = elms_link_wait(l, (left > 1000) ? 1000 : (int)left);

            if (rc == ELMS_LINK_CLOSED) {
                printf("connection lost\n");
                if (connect_retry(l, 30000) != 0)
                    break;
                printf("reconnected\n");
            }
        }
    } else {
        fprintf(stderr, "unknown mode\n");
    }

    print_stats(l);
    elms_link_destroy(l);
    return 0;
}
