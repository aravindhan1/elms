#include <signal.h>
#include <stdio.h>
#include <sys/wait.h>
#include <unistd.h>

int main(int argc, char *argv[])
{
    if (argc < 2) {
        fprintf(stderr, "usage: %s <command> [args...]\n", argv[0]);
        return 1;
    }

    fflush(stdout);

    pid_t pid = fork();
    if (pid < 0) {
        perror("fork");
        return 1;
    }

    if (pid == 0) {
        execvp(argv[1], &argv[1]);
        perror("execvp");
        _exit(127);
    }

    printf("runner: started pid %d (%s)\n", pid, argv[1]);
    fflush(stdout);

    int status = 0;
    pid_t ret = 0;
    for (int elapsed = 0; elapsed < 5; elapsed++) {
        ret = waitpid(pid, &status, WNOHANG);
        if (ret < 0) {
            perror("waitpid");
            return 1;
        }
        if (ret > 0)
            break;
        sleep(1);
    }

    if (ret == 0) {
        printf("runner: timeout after 5s, sending SIGTERM to %d\n", pid);
        kill(pid, SIGTERM);
        if (waitpid(pid, &status, 0) < 0) {
            perror("waitpid");
            return 1;
        }
    }

    if (WIFEXITED(status))
        printf("runner: exited with code %d\n", WEXITSTATUS(status));
    else if (WIFSIGNALED(status))
        printf("runner: killed by signal %d\n", WTERMSIG(status));

    return 0;
}