#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/signalfd.h>
#include <unistd.h>

#include "elms_process.h"

static void print_event(const elms_app_event_t *e)
{
    if (e->type == ELMS_APP_EV_RESTARTED) {
        printf("appmon: restarted as pid %d (failure count %d)\n",
               e->pid, e->failures);
    } else if (e->type == ELMS_APP_EV_EXITED) {
        if (e->signal != 0)
            printf("appmon: pid %d killed by signal %d (%s)\n",
                   e->pid, e->signal, strsignal(e->signal));
        else
            printf("appmon: pid %d exited with code %d\n",
                   e->pid, e->exit_code);

        if (e->gave_up)
            printf("appmon: giving up\n");
        else if (e->restart_in_ms >= 0)
            printf("appmon: restart #%d in %d ms\n",
                   e->failures, e->restart_in_ms);
    }
    fflush(stdout);
}

int main(int argc, char *argv[])
{
    if (argc < 2 || argv[1][0] != '/') {
        fprintf(stderr, "usage: %s /absolute/path [args...]\n", argv[0]);
        return 1;
    }

    sigset_t mask;
    sigemptyset(&mask);
    sigaddset(&mask, SIGCHLD);
    sigaddset(&mask, SIGINT);
    sigaddset(&mask, SIGTERM);
    if (sigprocmask(SIG_BLOCK, &mask, NULL) != 0) {
        perror("sigprocmask");
        return 1;
    }

    int sfd = signalfd(-1, &mask, SFD_CLOEXEC | SFD_NONBLOCK);
    if (sfd < 0) {
        perror("signalfd");
        return 1;
    }

    elms_app_config_t cfg = {
        .path          = argv[1],
        .argv          = &argv[1],
        .max_restarts  = 5,
        .base_delay_ms = 500,
        .max_delay_ms  = 8000,
        .stable_ms     = 10000,
        .stop_grace_ms = 3000,
    };

    elms_app_t app;
    if (elms_app_init(&app, &cfg) != 0 || elms_app_start(&app) != 0) {
        fprintf(stderr, "could not start %s\n", argv[1]);
        return 1;
    }
    printf("appmon: started %s as pid %d\n", argv[1], app.pid);

    struct pollfd pfd = { .fd = sfd, .events = POLLIN };

    while (app.state == ELMS_APP_RUNNING || app.state == ELMS_APP_BACKOFF) {
        int r = poll(&pfd, 1, elms_app_timeout_ms(&app));
        if (r < 0) {
            if (errno == EINTR)
                continue;
            perror("poll");
            break;
        }

        if (r > 0 && (pfd.revents & POLLIN)) {
            struct signalfd_siginfo si;
            while (read(sfd, &si, sizeof(si)) == (ssize_t)sizeof(si)) {
                if (si.ssi_signo == SIGINT || si.ssi_signo == SIGTERM) {
                    printf("appmon: stop requested\n");
                    elms_app_stop(&app);
                }
            }
        }

        elms_app_event_t ev;
        while (elms_app_poll(&app, &ev))
            print_event(&ev);
    }

    close(sfd);
    return 0;
}