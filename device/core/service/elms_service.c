#define _GNU_SOURCE

#include "elms_service.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define STATUS_TIMEOUT_MS  3000
#define ACTION_TIMEOUT_MS 15000

static const elms_svc_rule_t *g_rules;
static size_t g_nrules;

static long long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

int elms_svc_init(const elms_svc_rule_t *rules, size_t count)
{
    if (rules == NULL && count != 0)
        return -1;
    g_rules = rules;
    g_nrules = count;
    return 0;
}

static const elms_svc_rule_t *find_rule(const char *name)
{
    if (name == NULL)
        return NULL;
    for (size_t i = 0; i < g_nrules; i++)
        if (strcmp(g_rules[i].name, name) == 0)
            return &g_rules[i];             /* OUR string, not the caller's */
    return NULL;
}

/* Run /usr/bin/systemctl, keep the first line of stdout in 'out'.
 * Returns systemctl's exit code, or -1 on failure or timeout. */
static int run_systemctl(char *const argv[], char *out, size_t outlen,
                         int timeout_ms)
{
    int pfd[2];
    if (pipe2(pfd, O_CLOEXEC) != 0)
        return -1;

    fflush(NULL);
    pid_t pid = fork();
    if (pid < 0) {
        close(pfd[0]);
        close(pfd[1]);
        return -1;
    }

    if (pid == 0) {
        sigset_t none;
        sigemptyset(&none);
        sigprocmask(SIG_SETMASK, &none, NULL);

        int nul = open("/dev/null", O_WRONLY);
        if (nul >= 0) {
            dup2(nul, STDERR_FILENO);
            if (nul > STDERR_FILENO)
                close(nul);
        }
        dup2(pfd[1], STDOUT_FILENO);        /* dup2 clears close-on-exec here */
        char *const clean_env[] = { "PATH=/usr/bin:/bin", "LC_ALL=C", NULL };
        execve("/usr/bin/systemctl", argv, clean_env);
        _exit(127);
    }

    close(pfd[1]);                          /* parent only reads */

    size_t used = 0;
    out[0] = '\0';
    int timed_out = 0;
    long long deadline = now_ms() + timeout_ms;

    for (;;) {
        long long left = deadline - now_ms();
        if (left <= 0) {
            timed_out = 1;
            break;
        }

        struct pollfd p = { .fd = pfd[0], .events = POLLIN };
        int r = poll(&p, 1, (int)left);
        if (r < 0) {
            if (errno == EINTR)
                continue;
            break;
        }
        if (r == 0) {
            timed_out = 1;
            break;
        }

        char tmp[256];
        ssize_t n = read(pfd[0], tmp, sizeof(tmp));
        if (n < 0) {
            if (errno == EINTR)
                continue;
            break;
        }
        if (n == 0)
            break;                          /* EOF: child closed stdout */

        size_t room = outlen - 1 - used;
        size_t take = ((size_t)n < room) ? (size_t)n : room;
        memcpy(out + used, tmp, take);
        used += take;
        out[used] = '\0';
    }
    close(pfd[0]);
    out[strcspn(out, "\n")] = '\0';

    if (timed_out)
        kill(pid, SIGKILL);

    int status;
    pid_t w;
    while ((w = waitpid(pid, &status, 0)) < 0 && errno == EINTR)
        ;
    if (w < 0 || timed_out)
        return -1;
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

int elms_svc_status(const char *name, elms_svc_state_t *out)
{
    if (out == NULL)
        return ELMS_SVC_ERR;

    const elms_svc_rule_t *rule = find_rule(name);
    if (rule == NULL)
        return ELMS_SVC_DENIED;

    char *args[] = { "systemctl", "is-active", "--", (char *)rule->name, NULL };
    char buf[64];

    if (run_systemctl(args, buf, sizeof(buf), STATUS_TIMEOUT_MS) < 0 ||
        buf[0] == '\0')
        return ELMS_SVC_ERR;

    if      (strcmp(buf, "active") == 0)        *out = ELMS_SVC_ACTIVE;
    else if (strcmp(buf, "inactive") == 0)      *out = ELMS_SVC_INACTIVE;
    else if (strcmp(buf, "failed") == 0)        *out = ELMS_SVC_FAILED;
    else if (strcmp(buf, "activating") == 0)    *out = ELMS_SVC_ACTIVATING;
    else if (strcmp(buf, "deactivating") == 0)  *out = ELMS_SVC_DEACTIVATING;
    else                                        *out = ELMS_SVC_UNKNOWN;
    return ELMS_SVC_OK;
}

int elms_svc_action(const char *name, elms_svc_action_t act)
{
    const elms_svc_rule_t *rule = find_rule(name);
    if (rule == NULL)
        return ELMS_SVC_DENIED;

    const char *verb;
    unsigned bit;
    switch (act) {
    case ELMS_SVC_START:   verb = "start";   bit = ELMS_SVC_ALLOW_START;   break;
    case ELMS_SVC_STOP:    verb = "stop";    bit = ELMS_SVC_ALLOW_STOP;    break;
    case ELMS_SVC_RESTART: verb = "restart"; bit = ELMS_SVC_ALLOW_RESTART; break;
    default:               return ELMS_SVC_ERR;
    }

    if ((rule->allowed & bit) == 0)
        return ELMS_SVC_DENIED;

    char *args[] = { "systemctl", (char *)verb, "--", (char *)rule->name, NULL };
    char buf[64];

    return (run_systemctl(args, buf, sizeof(buf), ACTION_TIMEOUT_MS) == 0)
               ? ELMS_SVC_OK : ELMS_SVC_ERR;
}

const char *elms_svc_state_str(elms_svc_state_t s)
{
    switch (s) {
    case ELMS_SVC_ACTIVE:        return "active";
    case ELMS_SVC_INACTIVE:      return "inactive";
    case ELMS_SVC_FAILED:        return "failed";
    case ELMS_SVC_ACTIVATING:    return "activating";
    case ELMS_SVC_DEACTIVATING:  return "deactivating";
    default:                     return "unknown";
    }
}