#include <unistd.h>

int main(void)
{
    pid_t pid = fork();
    if (pid < 0)
        return 1;

    if (pid == 0)
        return 0;           /* child exits immediately */

    sleep(30);              /* parent never calls waitpid */
    return 0;
}