#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static const char *ALLOWED_SERVICES[] = { "elms-test.service", "ssh.service", NULL };
static const char *ALLOWED_ACTIONS[]  = { "start", "stop", "restart", NULL };

static const char *find_in(const char *const list[], const char *s)
{
    for (int i = 0; list[i] != NULL; i++)
        if (strcmp(list[i], s) == 0)
            return list[i];             /* return OUR copy, never the input */
    return NULL;
}

/* Run /usr/bin/systemctl with argv, capture the first line of stdout.
- Returns the exit code of systemctl, or -1 on failure. */
static int run_systemctl(char *const argv[], char *out, size_t outlen)
{
    int pfd[2];
    if (pipe(pfd) != 0)
        return -1;

    fflush(NULL);
    pid_t pid = fork();
    if (pid < 0) {
        close(pfd[0]);
        close(pfd[1]);
        return -1;
    }

    if (pid == 0) {
        close(pfd[0]);                          /* child only writes */
        dup2(pfd[1], STDOUT_FILENO);            /* stdout -> pipe */
        close(pfd[1]);
        execv("/usr/bin/systemctl", argv);
        _exit(127);
    }

    close(pfd[1]);                              /* parent only reads */

    size_t used = 0;
    char tmp[256];
    ssize_t n;
    while ((n = read(pfd[0], tmp, sizeof(tmp))) > 0) {
        size_t room = outlen - 1 - used;
        size_t take = ((size_t)n < room) ? (size_t)n : room;
        memcpy(out + used, tmp, take);
        used += take;                           /* keep draining so the child never blocks */
    }
    out[used] = '\0';
    out[strcspn(out, "\n")] = '\0';
    close(pfd[0]);

    int status;
    if (waitpid(pid, &status, 0) < 0)
        return -1;
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

int main(int argc, char *argv[])
{
    if (argc != 3) {
        fprintf(stderr, "usage: %s <status|start|stop|restart> <name.service>\n",
                argv[0]);
        return 1;
    }

    const char *svc = find_in(ALLOWED_SERVICES, argv[2]);
    if (svc == NULL) {
        fprintf(stderr, "DENIED: '%s' is not on the allowlist\n", argv[2]);
        return 2;
    }

    char out[128];
    int rc;

    if (strcmp(argv[1], "status") == 0) {
        char *args[] = { "systemctl", "is-active", "--", (char *)svc, NULL };
        rc = run_systemctl(args, out, sizeof(out));
        printf("%s: %s (exit %d)\n", svc, out[0] ? out : "unknown", rc);
        return 0;
    }

    const char *act = find_in(ALLOWED_ACTIONS, argv[1]);
    if (act == NULL) {
        fprintf(stderr, "DENIED: action '%s' is not allowed\n", argv[1]);
        return 2;
    }

    char *args[] = { "systemctl", (char *)act, "--", (char *)svc, NULL };
    rc = run_systemctl(args, out, sizeof(out));
    printf("%s %s -> exit %d\n", act, svc, rc);
    return (rc == 0) ? 0 : 1;
}
