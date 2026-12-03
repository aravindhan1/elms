#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static volatile sig_atomic_t g_child_event = 0;
static volatile sig_atomic_t g_stop = 0;

static void on_sigchld(int sig) { (void)sig; g_child_event = 1; }
static void on_stop(int sig)    { (void)sig; g_stop = 1; }

static int install(int sig, void (*fn)(int))
{
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = fn;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;            /* no SA_RESTART: let sleep() be interrupted */
    return sigaction(sig, &sa, NULL);
}

static pid_t start_child(char *const argv[])
{
    fflush(stdout);                         /* flush before fork */
    pid_t pid = fork();
    if (pid < 0) {
        perror("fork");
        return -1;
    }
    if (pid == 0) {
        execvp(argv[0], argv);
        perror("execvp");
        _exit(127);
    }
    return pid;
}

static void report(pid_t pid, int status)
{
    if (WIFEXITED(status)) {
        printf("supervisor: pid %d exited with code %d\n",
               pid, WEXITSTATUS(status));
    } else if (WIFSIGNALED(status)) {
        int sig = WTERMSIG(status);
        printf("supervisor: pid %d killed by signal %d (%s)%s\n",
               pid, sig, strsignal(sig),
               WCOREDUMP(status) ? " [core dumped]" : "");
    }
}

int main(int argc, char *argv[])
{
    if (argc < 2) {
        fprintf(stderr, "usage: %s <command> [args...]\n", argv[0]);
        return 1;
    }

    if (install(SIGCHLD, on_sigchld) != 0 ||
        install(SIGINT, on_stop) != 0 ||
        install(SIGTERM, on_stop) != 0) {
        perror("sigaction");
        return 1;
    }

    pid_t child = start_child(&argv[1]);
    if (child < 0)
        return 1;
    printf("supervisor: started %s as pid %d\n", argv[1], child);

    int restarts = 0;

    while (!g_stop && child > 0) {
        sleep(1);                           /* a signal wakes this early */

        if (!g_child_event)
            continue;
        g_child_event = 0;

        int status;
        pid_t r;
        while ((r = waitpid(-1, &status, WNOHANG)) > 0) {
            report(r, status);
            if (r == child) {
                int crashed = WIFSIGNALED(status) ||
                              (WIFEXITED(status) && WEXITSTATUS(status) != 0);

                if (crashed && restarts < 1) {
                    restarts++;
                    child = start_child(&argv[1]);
                    if (child < 0)
                        return 1;
                    printf("supervisor: restart #%d (started %s as pid %d)\n",
                           restarts, argv[1], child);
                } else {
                    child = -1;
                }
            }
        }
    }

    if (child > 0) {
        printf("supervisor: stopping child %d\n", child);
        kill(child, SIGTERM);
        waitpid(child, NULL, 0);
    }
    return 0;
}