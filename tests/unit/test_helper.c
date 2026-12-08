#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

static int g_run, g_fail;
#define CHECK(c) do { g_run++; if (!(c)) { g_fail++; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

static int query_helper(const char *sock, const char *req, size_t rlen, char *resp, size_t cap)
{
    int fd = socket(AF_UNIX, SOCK_SEQPACKET, 0);
    if (fd < 0) return -1;
    struct sockaddr_un a;
    memset(&a, 0, sizeof(a));
    a.sun_family = AF_UNIX;
    snprintf(a.sun_path, sizeof(a.sun_path), "%s", sock);
    if (connect(fd, (struct sockaddr *)&a, sizeof(a)) != 0) {
        close(fd);
        return -1;
    }
    if (send(fd, req, rlen, 0) < 0) {
        close(fd);
        return -1;
    }
    ssize_t n = recv(fd, resp, cap - 1, 0);
    close(fd);
    if (n <= 0) return -1;
    resp[n] = '\0';
    return 0;
}

int main(void)
{
    char cfgp[64], sockp[64], audp[64], uids[32];
    int pid_self = (int)getpid();
    snprintf(cfgp, sizeof(cfgp), "/tmp/elms_hcfg_%d.conf", pid_self);
    snprintf(sockp, sizeof(sockp), "/tmp/elms_hsock_%d.sock", pid_self);
    snprintf(audp, sizeof(audp), "/tmp/elms_haud_%d.jsonl", pid_self);
    snprintf(uids, sizeof(uids), "%u", (unsigned)geteuid());

    FILE *f = fopen(cfgp, "w");
    CHECK(f != NULL);
    fprintf(f, "[agent]\ndevice_id = H-TEST\n[services]\nssh.service = status\n[security]\nallow_service_actions = yes\n");
    fclose(f);

    pid_t hp = fork();
    if (hp == 0) {
        execl("./build/elms-helper", "elms-helper", "--allow-insecure-config",
              "--allow-uid", uids, "--config", cfgp, "--sock", sockp, "--audit", audp, (char *)NULL);
        _exit(127);
    }
    for (int i = 0; i < 1000 && access(sockp, F_OK) != 0; i++)
        usleep(10000);

    char resp[256] = {0}, big[400];
    memset(big, 'A', sizeof(big));

    CHECK(query_helper(sockp, "{\"service\":\"ssh.service\",\"action\":\"restart\"}", strlen("{\"service\":\"ssh.service\",\"action\":\"restart\"}"), resp, sizeof(resp)) == 0);
    CHECK(strstr(resp, "\"code\":\"denied\"") != NULL);

    CHECK(query_helper(sockp, "{\"service\":\"--version\",\"action\":\"restart\"}", strlen("{\"service\":\"--version\",\"action\":\"restart\"}"), resp, sizeof(resp)) == 0);
    CHECK(strstr(resp, "\"code\":\"denied\"") != NULL);

    CHECK(query_helper(sockp, big, sizeof(big), resp, sizeof(resp)) == 0);
    CHECK(strstr(resp, "\"code\":\"bad_request\"") != NULL);

    kill(hp, SIGTERM);
    waitpid(hp, NULL, 0);

    unlink(sockp);
    /* Wrong SO_PEERCRED UID test (--allow-uid 99999) */
    hp = fork();
    if (hp == 0) {
        execl("./build/elms-helper", "elms-helper", "--allow-insecure-config",
              "--allow-uid", "99999", "--config", cfgp, "--sock", sockp, "--audit", audp, (char *)NULL);
        _exit(127);
    }
    for (int i = 0; i < 1000 && access(sockp, F_OK) != 0; i++)
        usleep(10000);

    CHECK(query_helper(sockp, "{\"service\":\"ssh.service\",\"action\":\"restart\"}", strlen("{\"service\":\"ssh.service\",\"action\":\"restart\"}"), resp, sizeof(resp)) == 0);
    CHECK(strstr(resp, "\"code\":\"unauthorized\"") != NULL);

    kill(hp, SIGTERM);
    waitpid(hp, NULL, 0);
    unlink(cfgp);
    unlink(sockp);
    unlink(audp);

    printf("%d checks, %d failed\n", g_run, g_fail);
    return g_fail != 0;
}
