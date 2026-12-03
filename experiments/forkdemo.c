#include <stdio.h>
#include <sys/wait.h>
#include <unistd.h>
#include <signal.h>

int main(void)
{
    printf("Parent: pid=%d ppid=%d\n", getpid(), getppid());
    fflush(stdout);
    pid_t pid = fork();
    if (pid < 0) {
        perror("fork");
        return 1;
    }

    if (pid == 0) {
        /* This branch runs only in the child. */
        printf("Child:  pid=%d ppid=%d\n", getpid(), getppid());
        return 7;                       /* the child's exit code */
        //raise(SIGTERM);
    }


    /* This part runs only in the parent. */
    int status;
    if (waitpid(pid, &status, 0) < 0) {
        perror("waitpid");
        return 1;
    }
    //sleep(30);

    if (WIFEXITED(status))
        printf("Parent: child %d exited with code %d\n",
               pid, WEXITSTATUS(status));
    else if (WIFSIGNALED(status))
        printf("Parent: child %d killed by signal %d\n",
               pid, WTERMSIG(status));
    
    return 0;
}