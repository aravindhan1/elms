#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/signalfd.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define MAX_RESTARTS  5
#define BASE_DELAY_MS 500
#define MAX_DELAY_MS  8000
#define STABLE_SEC    10

static sigset_t g_oldmask;

static long long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static pid_t start_child(char *const argv[])
{
    fflush(stdout);
    pid_t pid = fork();
    if (pid < 0) {
        perror("fork");
        return -1;
    }
    if (pid == 0) {
        sigprocmask(SIG_SETMASK, &g_oldmask, NULL);   /* undo the blocking */
        execvp(argv[0], argv);
        perror("execvp");
        _exit(127);
    }
    return pid;
}

static void report(pid_t pid, int status)
{
    if (WIFEXITED(status))
        printf("supervisor: pid %d exited with code %d\n",
               pid, WEXITSTATUS(status));
    else if (WIFSIGNALED(status))
        printf("supervisor: pid %d killed by signal %d (%s)\n",
               pid, WTERMSIG(status), strsignal(WTERMSIG(status)));
}

int main(int argc, char *argv[])
{
    if (argc < 2) {
        fprintf(stderr, "usage: %s <command> [args...]\n", argv[0]);
        return 1;
    }

    sigset_t mask;
    sigemptyset(&mask);
    sigaddset(&mask, SIGCHLD);
    sigaddset(&mask, SIGINT);
    sigaddset(&mask, SIGTERM);
    if (sigprocmask(SIG_BLOCK, &mask, &g_oldmask) != 0) {
        perror("sigprocmask");
        return 1;
    }

    int sfd = signalfd(-1, &mask, SFD_CLOEXEC);
    if (sfd < 0) {
        perror("signalfd");
        return 1;
    }

    pid_t child = start_child(&argv[1]);
    if (child < 0)
        return 1;
    long long started = now_ms();
    int failures = 0;
    long long restart_at = 0;               /* 0 = no restart pending */
    int stopping = 0;
    printf("supervisor: started %s as pid %d\n", argv[1], child);

    struct pollfd pfd = { .fd = sfd, .events = POLLIN };

    for (;;) {
        if (child < 0 && restart_at == 0)
            break;                          /* nothing running or pending */

        int timeout = -1;                   /* wait forever by default */
        if (child < 0) {                    /* waiting to restart */
            long long left = restart_at - now_ms();
            timeout = (left > 0) ? (int)left : 0;
        }

        int r = poll(&pfd, 1, timeout);
        if (r < 0) {
            if (errno == EINTR)
                continue;
            perror("poll");
            break;
        }

        if (r > 0 && (pfd.revents & POLLIN)) {
            struct signalfd_siginfo si;
            if (read(sfd, &si, sizeof(si)) != (ssize_t)sizeof(si))
                continue;

            if (si.ssi_signo == SIGINT || si.ssi_signo == SIGTERM) {
                stopping = 1;
                restart_at = 0;
                if (child > 0)
                    kill(child, SIGTERM);
            }
        }

        /* Reap every dead child (signals can merge, so loop). */
        int status;
        pid_t w;
        while ((w = waitpid(-1, &status, WNOHANG)) > 0) {
            if (w != child)
                continue;
            report(w, status);
            child = -1;

            int ok = WIFEXITED(status) && WEXITSTATUS(status) == 0;
            if (ok || stopping)
                continue;                   /* no restart */

            if (now_ms() - started > STABLE_SEC * 1000LL)
                failures = 0;               /* it ran long enough */

            if (failures >= MAX_RESTARTS) {
                printf("supervisor: giving up after %d restarts\n", failures);
                continue;
            }

            int delay = BASE_DELAY_MS << failures;
            if (delay > MAX_DELAY_MS)
                delay = MAX_DELAY_MS;
            failures++;
            printf("supervisor: restart #%d in %d ms\n", failures, delay);
            restart_at = now_ms() + delay;
        }

        /* Time to restart? */
        if (child < 0 && restart_at != 0 && now_ms() >= restart_at) {
            restart_at = 0;
            child = start_child(&argv[1]);
            if (child < 0)
                break;
            started = now_ms();
            printf("supervisor: restarted as pid %d\n", child);
        }
    }

    close(sfd);
    return 0;
}