#include "elms_process.h"

#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* ---------- process listing (your proclist, as a function) ---------- */

static int all_digits(const char *s)
{
    if (*s == '\0')
        return 0;
    for (; *s != '\0'; s++)
        if (*s < '0' || *s > '9')
            return 0;
    return 1;
}

static int read_one(int pid, long hz, long page_kb, elms_proc_info_t *out)
{
    char path[64], buf[1024];

    snprintf(path, sizeof(path), "/proc/%d/stat", pid);
    FILE *fp = fopen(path, "r");
    if (fp == NULL)
        return -1;                      /* process may be gone: not an error */

    size_t n = fread(buf, 1, sizeof(buf) - 1, fp);
    fclose(fp);
    if (n == 0)
        return -1;
    buf[n] = '\0';

    char *lp = strchr(buf, '(');        /* FIRST '(' */
    char *rp = strrchr(buf, ')');       /* LAST ')' */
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

    out->pid = pid;
    out->cpu_seconds = (double)(ut + st) / (double)hz;

    out->rss_kb = 0;
    snprintf(path, sizeof(path), "/proc/%d/statm", pid);
    fp = fopen(path, "r");
    if (fp != NULL) {
        unsigned long pages;
        if (fscanf(fp, "%*s %lu", &pages) == 1)
            out->rss_kb = pages * (unsigned long)page_kb;
        fclose(fp);
    }
    return 0;
}

int elms_proc_list(elms_proc_info_t *out, size_t max, size_t *count)
{
    if (out == NULL || count == NULL || max == 0)
        return -1;

    DIR *d = opendir("/proc");
    if (d == NULL)
        return -1;

    long hz = sysconf(_SC_CLK_TCK);
    if (hz <= 0)
        hz = 100;
    long page_kb = sysconf(_SC_PAGESIZE) / 1024;
    if (page_kb <= 0)
        page_kb = 4;

    size_t n = 0;
    struct dirent *de;
    while (n < max && (de = readdir(d)) != NULL) {
        if (!all_digits(de->d_name))
            continue;
        if (read_one(atoi(de->d_name), hz, page_kb, &out[n]) == 0)
            n++;
    }
    closedir(d);

    *count = n;
    return 0;
}

/* ---------- managed application ---------- */

static long long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static int spawn(elms_app_t *app)
{
    fflush(NULL);                       /* flush before fork */

    pid_t pid = fork();
    if (pid < 0)
        return -1;

    if (pid == 0) {
        sigset_t none;                  /* the caller may block signals */
        sigemptyset(&none);             /* (for signalfd): the child must not */
        sigprocmask(SIG_SETMASK, &none, NULL);   /* inherit that */

        execv(app->cfg.path, app->cfg.argv);
        _exit(127);
    }

    app->pid = pid;
    app->started_ms = now_ms();
    app->state = ELMS_APP_RUNNING;
    return 0;
}

int elms_app_init(elms_app_t *app, const elms_app_config_t *cfg)
{
    if (app == NULL || cfg == NULL || cfg->path == NULL ||
        cfg->path[0] != '/' || cfg->argv == NULL)
        return -1;

    memset(app, 0, sizeof(*app));
    app->cfg = *cfg;
    app->state = ELMS_APP_STOPPED;
    app->pid = -1;
    return 0;
}

int elms_app_start(elms_app_t *app)
{
    if (app == NULL)
        return -1;
    if (app->state == ELMS_APP_RUNNING || app->state == ELMS_APP_BACKOFF)
        return -1;

    app->failures = 0;
    app->stopping = 0;
    app->kill_at_ms = 0;
    return spawn(app);
}

void elms_app_stop(elms_app_t *app)
{
    if (app == NULL)
        return;

    if (app->state == ELMS_APP_BACKOFF) {
        app->state = ELMS_APP_STOPPED;  /* nothing running: just cancel */
        return;
    }
    if (app->state != ELMS_APP_RUNNING)
        return;

    if (!app->stopping) {
        app->stopping = 1;
        kill(app->pid, SIGTERM);        /* polite first */
        app->kill_at_ms = now_ms() + (long long)app->cfg.stop_grace_ms;
    } else {
        kill(app->pid, SIGKILL);        /* asked twice: force it */
        app->kill_at_ms = 0;
    }
}

int elms_app_poll(elms_app_t *app, elms_app_event_t *ev)
{
    if (app == NULL || ev == NULL)
        return 0;

    memset(ev, 0, sizeof(*ev));
    ev->restart_in_ms = -1;
    long long now = now_ms();

    if (app->state == ELMS_APP_RUNNING) {
        if (app->stopping && app->kill_at_ms != 0 && now >= app->kill_at_ms) {
            kill(app->pid, SIGKILL);    /* grace period over */
            app->kill_at_ms = 0;
        }

        int status = 0;
        pid_t w = waitpid(app->pid, &status, WNOHANG);
        if (w == 0 || (w < 0 && errno == EINTR))
            return 0;

        ev->type = ELMS_APP_EV_EXITED;
        ev->pid = app->pid;
        if (w > 0 && WIFEXITED(status))
            ev->exit_code = WEXITSTATUS(status);
        else if (w > 0 && WIFSIGNALED(status))
            ev->signal = WTERMSIG(status);
        else
            ev->exit_code = -1;         /* lost track of the child */

        app->pid = -1;

        int clean = (w > 0 && WIFEXITED(status) && WEXITSTATUS(status) == 0);
        if (clean || app->stopping || w < 0) {
            app->state = ELMS_APP_STOPPED;
            app->stopping = 0;
            app->kill_at_ms = 0;
            return 1;
        }

        if (now - app->started_ms > (long long)app->cfg.stable_ms)
            app->failures = 0;

        if (app->failures >= app->cfg.max_restarts) {
            app->state = ELMS_APP_FAILED;
            ev->gave_up = 1;
            ev->failures = app->failures;
            return 1;
        }

        unsigned long long delay = app->cfg.base_delay_ms;
        for (int i = 0; i < app->failures && delay < app->cfg.max_delay_ms; i++)
            delay *= 2;
        if (delay > app->cfg.max_delay_ms)
            delay = app->cfg.max_delay_ms;

        app->failures++;
        app->restart_at_ms = now + (long long)delay;
        app->state = ELMS_APP_BACKOFF;

        ev->restart_in_ms = (int)delay;
        ev->failures = app->failures;
        return 1;
    }

    if (app->state == ELMS_APP_BACKOFF && now >= app->restart_at_ms) {
        if (spawn(app) != 0) {
            app->state = ELMS_APP_FAILED;
            ev->type = ELMS_APP_EV_EXITED;
            ev->exit_code = -1;
            ev->gave_up = 1;
            return 1;
        }
        ev->type = ELMS_APP_EV_RESTARTED;
        ev->pid = app->pid;
        ev->failures = app->failures;
        return 1;
    }

    return 0;
}

int elms_app_timeout_ms(const elms_app_t *app)
{
    if (app == NULL)
        return -1;

    long long target = 0;
    if (app->state == ELMS_APP_BACKOFF)
        target = app->restart_at_ms;
    else if (app->state == ELMS_APP_RUNNING && app->stopping &&
             app->kill_at_ms != 0)
        target = app->kill_at_ms;
    else
        return -1;

    long long left = target - now_ms();
    if (left < 0)
        left = 0;
    if (left > INT_MAX)
        left = INT_MAX;
    return (int)left;
}