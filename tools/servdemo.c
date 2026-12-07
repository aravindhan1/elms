#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/signalfd.h>
#include <sys/timerfd.h>
#include <unistd.h>

#include "elms_server.h"

static elms_loop_t g_loop;

static void on_signal(int fd, uint32_t ev, void *arg)
{
    (void)ev;
    (void)arg;

    struct signalfd_siginfo si;
    ssize_t r = read(fd, &si, sizeof(si));
    (void)r;
    printf("signal received, stopping\n");
    elms_loop_stop(&g_loop);
}

static void on_connect(elms_client_t *c, void *arg)
{
    (void)arg;
    printf("+ %s\n", elms_client_peer(c));
}

static void on_close(elms_client_t *c, elms_close_reason_t why, void *arg)
{
    (void)arg;
    printf("- %s (%s)\n", elms_client_peer(c), elms_close_reason_str(why));
}

static void on_message(elms_client_t *c, const elms_msg_t *m, void *arg)
{
    (void)arg;
    printf("  %s: type %u id %u, %u bytes\n", elms_client_peer(c),
           m->type, m->request_id, m->payload_len);
    elms_client_send(c, m->type, ELMS_FLAG_RESPONSE, m->request_id,
                     m->payload, m->payload_len);               /* echo for now */
}

static elms_server_t *g_srv;
static unsigned g_tick;

static void on_tick(int fd, uint32_t ev, void *arg)
{
    (void)ev;
    (void)arg;

    uint64_t n;
    ssize_t r = read(fd, &n, sizeof(n));
    (void)r;

    char msg[32];
    int len = snprintf(msg, sizeof(msg), "tick %u", ++g_tick);
    elms_server_broadcast(g_srv, ELMS_MSG_EVENT, 0, 0, msg, (uint32_t)len);
}

int main(int argc, char *argv[])
{
    int port = (argc > 1) ? atoi(argv[1]) : 5555;
    setvbuf(stdout, NULL, _IOLBF, 0);

    sigset_t mask;
    sigemptyset(&mask);
    sigaddset(&mask, SIGINT);
    sigaddset(&mask, SIGTERM);
    sigprocmask(SIG_BLOCK, &mask, NULL);
    int sfd = signalfd(-1, &mask, SFD_CLOEXEC | SFD_NONBLOCK);

    if (sfd < 0 || elms_loop_init(&g_loop) != 0) {
        perror("setup");
        return 1;
    }
    elms_watch_t *sw = elms_loop_add(&g_loop, sfd, EPOLLIN, on_signal, NULL);

    elms_server_cfg_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.port = port;
    cfg.max_clients = 8;
    cfg.max_request_payload = 4096;
    cfg.idle_timeout_ms = 30000;
    cfg.on_connect = on_connect;
    cfg.on_message = on_message;
    cfg.on_close = on_close;

    elms_server_t *srv = elms_server_create(&g_loop, &cfg);
    if (srv == NULL) {
        perror("elms_server_create");
        return 1;
    }
    g_srv = srv;
    int tfd = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
    struct itimerspec its = { .it_interval = { .tv_sec = 2 },
                              .it_value    = { .tv_sec = 2 } };
    if (tfd < 0 || timerfd_settime(tfd, 0, &its, NULL) != 0) {
        perror("timerfd");
        return 1;
    }
    elms_watch_t *tw = elms_loop_add(&g_loop, tfd, EPOLLIN, on_tick, NULL);
    printf("listening on port %d (idle timeout 30 s)\n", elms_server_port(srv));

    elms_loop_run(&g_loop);

    elms_server_destroy(srv);
    elms_loop_del(&g_loop, tw);
    close(tfd);
    elms_loop_del(&g_loop, sw);
    close(sfd);
    elms_loop_close(&g_loop);
    return 0;
}
