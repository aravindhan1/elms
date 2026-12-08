#define _GNU_SOURCE
#include "t.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#include "elms_hcall.h"
#include "elms_loop.h"
#include "elms_time.h"

typedef struct {
    int  done;
    int  status;
    char body[65536];
} hres_t;

static void on_res(int status, const uint8_t *resp, size_t n, void *arg)
{
    hres_t *r = arg;
    r->done++;
    r->status = status;
    r->body[0] = '\0';
    if (resp != NULL && n > 0) {
        size_t cp = n < sizeof(r->body) - 1 ? n : sizeof(r->body) - 1;
        memcpy(r->body, resp, cp);
        r->body[cp] = '\0';
    }
}

static void pump_until(elms_loop_t *l, const int *flag, int target, int max_ms)
{
    long long end = elms_now_ms() + max_ms;
    while (*flag < target && elms_now_ms() < end)
        (void)elms_loop_run_once(l, 20);
}

int main(void)
{
    char dir[] = "/tmp/elms_thcall_XXXXXX";
    CHECK(mkdtemp(dir) != NULL);

    char cfgp[256], sockp[256];
    snprintf(cfgp, sizeof(cfgp), "%s/agent.conf", dir);
    snprintf(sockp, sizeof(sockp), "%s/helper.sock", dir);

    FILE *f = fopen(cfgp, "w");
    CHECK(f != NULL);
    fprintf(f, "[services]\nssh.service = status\n");
    fclose(f);

    /* 1. Helper unreachable -> status -3 */
    elms_loop_t loop;
    CHECK(elms_loop_init(&loop) == 0);
    elms_hcall_t *hc = elms_hcall_create(&loop, sockp);
    CHECK(hc != NULL);

    hres_t r0;
    memset(&r0, 0, sizeof(r0));
    CHECK(elms_hcall_submit(hc, "{\"op\":\"version\"}", 16, 500, on_res, &r0) == 0);
    pump_until(&loop, &r0.done, 1, 500);
    CHECK(r0.done == 1 && r0.status == -3);

    /* 2. Spawn test helper built with -DELMS_DIAG_TEST */
    pid_t hpid = fork();
    CHECK(hpid >= 0);
    if (hpid == 0) {
        char uid_s[32];
        snprintf(uid_s, sizeof(uid_s), "%u", (unsigned)getuid());
        execl("build/elms-helper-test", "elms-helper-test",
              "--config", cfgp, "--sock", sockp, "--audit", "",
              "--allow-insecure-config", "--allow-uid", uid_s, (char *)NULL);
        _exit(127);
    }

    struct stat st;
    for (int i = 0; i < 200 && stat(sockp, &st) != 0; i++)
        usleep(10000);
    CHECK(stat(sockp, &st) == 0);

    /* 3. Queue 3 concurrent requests (version + test-echo + test-exit3) */
    hres_t r1, r2, r3;
    memset(&r1, 0, sizeof(r1));
    memset(&r2, 0, sizeof(r2));
    memset(&r3, 0, sizeof(r3));

    const char *q1 = "{\"op\":\"version\"}";
    const char *q2 = "{\"op\":\"diag\",\"name\":\"test-echo\"}";
    const char *q3 = "{\"op\":\"diag\",\"name\":\"test-exit3\"}";

    CHECK(elms_hcall_submit(hc, q1, strlen(q1), 2000, on_res, &r1) == 0);
    CHECK(elms_hcall_submit(hc, q2, strlen(q2), 2000, on_res, &r2) == 0);
    CHECK(elms_hcall_submit(hc, q3, strlen(q3), 2000, on_res, &r3) == 0);
    CHECK(elms_hcall_pending(hc) >= 2);

    long long end = elms_now_ms() + 3000;
    while ((r1.done + r2.done + r3.done) < 3 && elms_now_ms() < end)
        (void)elms_loop_run_once(&loop, 20);

    CHECK(r1.done == 1 && r1.status == 0 && strstr(r1.body, "\"version\":2") != NULL);
    CHECK(r2.done == 1 && r2.status == 0 && strstr(r2.body, "\"exit\":0") != NULL &&
          strstr(r2.body, "hello") != NULL);
    CHECK(r3.done == 1 && r3.status == 0 && strstr(r3.body, "\"exit\":3") != NULL);

    /* 4. Flood cap + truncation */
    hres_t r4;
    memset(&r4, 0, sizeof(r4));
    const char *q4 = "{\"op\":\"diag\",\"name\":\"test-flood\"}";
    CHECK(elms_hcall_submit(hc, q4, strlen(q4), 3000, on_res, &r4) == 0);
    pump_until(&loop, &r4.done, 1, 3000);
    CHECK(r4.done == 1 && r4.status == 0 && strstr(r4.body, "\"truncated\":true") != NULL);

    /* 5. Timeout + SIGKILL process group */
    hres_t r5;
    memset(&r5, 0, sizeof(r5));
    const char *q5 = "{\"op\":\"diag\",\"name\":\"test-sleep\"}";
    CHECK(elms_hcall_submit(hc, q5, strlen(q5), 2500, on_res, &r5) == 0);
    pump_until(&loop, &r5.done, 1, 3000);
    CHECK(r5.done == 1 && r5.status == 0 && strstr(r5.body, "\"timed_out\":true") != NULL);

    /* 6. Signal termination */
    hres_t r6;
    memset(&r6, 0, sizeof(r6));
    const char *q6 = "{\"op\":\"diag\",\"name\":\"test-signal\"}";
    CHECK(elms_hcall_submit(hc, q6, strlen(q6), 2000, on_res, &r6) == 0);
    pump_until(&loop, &r6.done, 1, 2000);
    CHECK(r6.done == 1 && r6.status == 0 && strstr(r6.body, "\"signal\":") != NULL);

    /* 7. Unknown diagnostic -> not_found */
    hres_t r7;
    memset(&r7, 0, sizeof(r7));
    const char *q7 = "{\"op\":\"diag\",\"name\":\"no-such-diag\"}";
    CHECK(elms_hcall_submit(hc, q7, strlen(q7), 2000, on_res, &r7) == 0);
    pump_until(&loop, &r7.done, 1, 2000);
    CHECK(r7.done == 1 && r7.status == 0 && strstr(r7.body, "\"code\":\"not_found\"") != NULL);

    elms_hcall_destroy(hc);
    elms_loop_close(&loop);

    kill(hpid, SIGTERM);
    waitpid(hpid, NULL, 0);
    unlink(sockp);
    unlink(cfgp);
    rmdir(dir);

    T_DONE("test_hcall");
}
