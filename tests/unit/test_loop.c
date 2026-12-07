#include <stdint.h>
#include <stdio.h>
#include <unistd.h>

#include "elms_loop.h"

static elms_loop_t g_loop;
static elms_watch_t *g_w[2];
static int g_calls;

static void cb(int fd, uint32_t ev, void *arg)
{
    (void)ev;
    int me = (int)(intptr_t)arg;

    char b[8];
    ssize_t r = read(fd, b, sizeof(b));
    (void)r;

    g_calls++;
    elms_loop_del(&g_loop, g_w[1 - me]);
    g_w[1 - me] = NULL;        /* remove the other one */
}

int main(void)
{
    int p[2][2];

    if (elms_loop_init(&g_loop) != 0 || pipe(p[0]) != 0 || pipe(p[1]) != 0) {
        perror("setup");
        return 2;
    }

    for (int i = 0; i < 2; i++)
        g_w[i] = elms_loop_add(&g_loop, p[i][0], EPOLLIN, cb, (void *)(intptr_t)i);
    for (int i = 0; i < 2; i++) {
        ssize_t w = write(p[i][1], "x", 1);
        (void)w;
    }

    int n = elms_loop_run_once(&g_loop, 500);
    printf("events fetched: %d, callbacks run: %d\n", n, g_calls);
    int ok = (n == 2 && g_calls == 1);

    elms_loop_del(&g_loop, g_w[0]);
    elms_loop_del(&g_loop, g_w[1]);             /* one of these is already dead */
    for (int i = 0; i < 2; i++) {
        close(p[i][0]);
        close(p[i][1]);
    }
    elms_loop_close(&g_loop);

    printf("%s\n", ok ? "ok" : "FAIL");
    return ok ? 0 : 1;
}
