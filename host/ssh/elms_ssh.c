#define _GNU_SOURCE

#include "elms_ssh.h"
#include "elms_rc.h"
#include "elms_time.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static void log_shell_event(const char *dev, const char *user, const char *phase,
                            long long dur_ms, int status)
{
    const char *home = getenv("HOME");
    if (home == NULL || home[0] == '\0')
        return;
    char d1[256], d2[256], d3[256], lp[280];
    snprintf(d1, sizeof(d1), "%s/.local", home);
    snprintf(d2, sizeof(d2), "%s/.local/state", home);
    snprintf(d3, sizeof(d3), "%s/.local/state/elms", home);
    (void)mkdir(d1, 0700);
    (void)mkdir(d2, 0700);
    (void)mkdir(d3, 0700);
    snprintf(lp, sizeof(lp), "%s/shell.log", d3);
    FILE *fp = fopen(lp, "a");
    if (fp == NULL)
        return;
    time_t now = time(NULL);
    if (strcmp(phase, "start") == 0)
        fprintf(fp, "ts=%lld event=start device=%s user=%s\n", (long long)now, dev, user);
    else
        fprintf(fp, "ts=%lld event=end device=%s user=%s duration_ms=%lld status=%d\n",
                (long long)now, dev, user, dur_ms, status);
    fclose(fp);
}

int elms_ssh_run(const elms_fleet_dev_t *d)
{
    const char *ssh_bin = (access("/usr/bin/ssh", X_OK) == 0) ? "/usr/bin/ssh"
                        : (access("/bin/ssh", X_OK) == 0)     ? "/bin/ssh" : NULL;
    if (ssh_bin == NULL) {
        fprintf(stderr, "ssh binary not found\n");
        return RC_CONFIG;
    }
    if (!elms_fleet_valid_ssh_host(d->host) || !elms_fleet_valid_ssh_user(d->ssh_user)) {
        fprintf(stderr, "invalid ssh host or user\n");
        return RC_CONFIG;
    }

    char port_s[16];
    snprintf(port_s, sizeof(port_s), "%d", d->ssh_port > 0 ? d->ssh_port : 22);

    char *argv[16];
    int k = 0;
    argv[k++] = "ssh";
    argv[k++] = "-o"; argv[k++] = "StrictHostKeyChecking=yes";
    argv[k++] = "-o"; argv[k++] = "ServerAliveInterval=15";
    argv[k++] = "-o"; argv[k++] = "ServerAliveCountMax=3";
    if (d->ssh_port > 0 && d->ssh_port != 22) {
        argv[k++] = "-p";
        argv[k++] = port_s;
    }
    if (d->ssh_key[0] != '\0') {
        argv[k++] = "-i";
        argv[k++] = (char *)d->ssh_key;
    }
    argv[k++] = "-l";
    argv[k++] = (char *)d->ssh_user;
    argv[k++] = "--";
    argv[k++] = (char *)d->host;
    argv[k] = NULL;

    long long t0 = elms_now_ms();
    log_shell_event(d->name, d->ssh_user, "start", 0, 0);

    fflush(NULL);
    pid_t pid = fork();
    if (pid < 0) {
        perror("fork");
        return RC_REQUEST;
    }
    if (pid == 0) {
        execv(ssh_bin, argv);
        _exit(127);
    }
    int st = 0;
    (void)waitpid(pid, &st, 0);
    int code = WIFEXITED(st) ? WEXITSTATUS(st) : 128;
    log_shell_event(d->name, d->ssh_user, "end", elms_now_ms() - t0, code);
    return code;
}
