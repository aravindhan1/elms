#define _GNU_SOURCE

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/signalfd.h>
#include <unistd.h>

#include <libgen.h>
#include <sys/stat.h>

#include "elms_agent.h"
#include "elms_roles.h"

static elms_loop_t g_loop;
static elms_agent_t *g_agent;
static const char *g_cfg_path;

static void on_signal(int fd, uint32_t ev, void *arg)
{
    struct signalfd_siginfo si;

    (void)ev;
    (void)arg;
    while (read(fd, &si, sizeof(si)) == (ssize_t)sizeof(si)) {
        if (si.ssi_signo == SIGHUP) {
            elms_agent_reopen_audit(g_agent);
            if (g_cfg_path != NULL)
                (void)elms_agent_reload(g_agent, g_cfg_path);
            continue;
        }
        fprintf(stderr, "[info] agent: signal %u, shutting down\n", si.ssi_signo);
        elms_loop_stop(&g_loop);
    }
}

static void usage(void)
{
    fprintf(stderr, "usage: elms-agent [--config FILE] [--port N] [--bind IP] [--check] [--allow-insecure-config] [--version]\n");
}

int main(int argc, char *argv[])
{
    const char *path = NULL, *bind_ip = NULL;
    int port = 0, check_only = 0, allow_insecure = 0;
    elms_config_t cfg;
    char err[200];

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--config") == 0 && i + 1 < argc)      path = argv[++i];
        else if (strcmp(argv[i], "--port") == 0 && i + 1 < argc)   port = atoi(argv[++i]);
        else if (strcmp(argv[i], "--bind") == 0 && i + 1 < argc)   bind_ip = argv[++i];
        else if (strcmp(argv[i], "--check") == 0)                  check_only = 1;
        else if (strcmp(argv[i], "--allow-insecure-config") == 0)  allow_insecure = 1;
        else if (strcmp(argv[i], "--version") == 0) {
            printf("elms-agent %s\n", ELMS_AGENT_VERSION);
            return 0;
        } else {
            usage();
            return 1;
        }
    }

    g_cfg_path = path;
    elms_config_defaults(&cfg);
    if (path != NULL) {
        if (!allow_insecure && elms_config_check_perms(path, err, sizeof(err)) != 0) {
            fprintf(stderr, "config error: %s\n", err);
            return 1;
        }
        if (elms_config_load(path, &cfg, err, sizeof(err)) != 0) {
            fprintf(stderr, "config error: %s\n", err);
            return 1;
        }
    }
    if (port > 0)
        cfg.port = port;
    if (bind_ip != NULL)
        snprintf(cfg.bind_ip, sizeof(cfg.bind_ip), "%s", bind_ip);
    if (path != NULL) {                         /* Section 7 checks, also run by --check */
        char terr[160], dcopy[260];
        struct stat dst;

        if (cfg.token_file[0] != '\0') {
            elms_tokens_t tt;
            if (elms_tokens_load(cfg.token_file, &tt, terr, sizeof(terr)) != 0) {
                fprintf(stderr, "config error: %s\n", terr);
                return 1;
            }
        }
        if (cfg.faults_state_file[0] != '\0') {
            snprintf(dcopy, sizeof(dcopy), "%s", cfg.faults_state_file);
            if (stat(dirname(dcopy), &dst) != 0 || !S_ISDIR(dst.st_mode)) {
                fprintf(stderr, "config error: the directory of state_file does not exist\n");
                return 1;
            }
        }
    }
    if (check_only) {
        printf("config ok: device %s, port %d, %d service rule(s), %d recovery unit(s)\n",
               cfg.device_id, cfg.port, cfg.n_services, cfg.n_rec_units);
        return 0;
    }

    signal(SIGPIPE, SIG_IGN);
    setvbuf(stdout, NULL, _IOLBF, 0);

    sigset_t mask;
    sigemptyset(&mask);
    sigaddset(&mask, SIGINT);
    sigaddset(&mask, SIGTERM);
    sigaddset(&mask, SIGHUP);
    sigprocmask(SIG_BLOCK, &mask, NULL);
    int sfd = signalfd(-1, &mask, SFD_CLOEXEC | SFD_NONBLOCK);

    if (sfd < 0 || elms_loop_init(&g_loop) != 0) {
        perror("setup");
        return 1;
    }
    elms_watch_t *sw = elms_loop_add(&g_loop, sfd, EPOLLIN, on_signal, NULL);
    g_agent = elms_agent_create(&g_loop, &cfg);
    if (sw == NULL || g_agent == NULL) {
        fprintf(stderr, "cannot start the agent (port %d in use, or a bad bind address?)\n", cfg.port);
        return 1;
    }

    elms_loop_run(&g_loop);

    elms_agent_destroy(g_agent);
    g_agent = NULL;
    elms_loop_del(&g_loop, sw);
    close(sfd);
    elms_loop_close(&g_loop);
    return 0;
}
