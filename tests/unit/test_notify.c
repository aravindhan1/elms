#define _GNU_SOURCE
#include "t.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include "elms_notify.h"
#include "elms_tls.h"

int main(void)
{
    /* 1. Unset NOTIFY_SOCKET -> no-op 0 */
    unsetenv("NOTIFY_SOCKET");
    CHECK(elms_notify("READY=1") == 0);
    CHECK(elms_notify("") == -1);
    CHECK(elms_notify(NULL) == -1);

    /* 2. Unix datagram socket */
    char dir[] = "/tmp/elms_tnot_XXXXXX";
    CHECK(mkdtemp(dir) != NULL);
    char sp[256];
    snprintf(sp, sizeof(sp), "%s/notify.sock", dir);

    int sfd = socket(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    CHECK(sfd >= 0);
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%.107s", sp);
    CHECK(bind(sfd, (struct sockaddr *)&addr, sizeof(addr)) == 0);

    setenv("NOTIFY_SOCKET", sp, 1);
    CHECK(elms_notify("READY=1") == 0);
    char buf[64] = "";
    ssize_t n = recv(sfd, buf, sizeof(buf) - 1, 0);
    CHECK(n == 7 && strcmp(buf, "READY=1") == 0);
    close(sfd);
    unlink(sp);
    rmdir(dir);

    /* 3. Abstract socket (@) */
    int afd = socket(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    CHECK(afd >= 0);
    char aname[64];
    snprintf(aname, sizeof(aname), "elms_test_notify_%d", (int)getpid());
    struct sockaddr_un aaddr;
    memset(&aaddr, 0, sizeof(aaddr));
    aaddr.sun_family = AF_UNIX;
    aaddr.sun_path[0] = '\0';
    memcpy(aaddr.sun_path + 1, aname, strlen(aname));
    socklen_t alen = (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 1 + strlen(aname));
    CHECK(bind(afd, (struct sockaddr *)&aaddr, alen) == 0);

    char env_a[80];
    snprintf(env_a, sizeof(env_a), "@%s", aname);
    setenv("NOTIFY_SOCKET", env_a, 1);
    CHECK(elms_notify("WATCHDOG=1") == 0);
    memset(buf, 0, sizeof(buf));
    n = recv(afd, buf, sizeof(buf) - 1, 0);
    CHECK(n == 10 && strcmp(buf, "WATCHDOG=1") == 0);
    close(afd);
    unsetenv("NOTIFY_SOCKET");

    /* 4. Watchdog interval calculation & WATCHDOG_PID check */
    unsetenv("WATCHDOG_USEC");
    unsetenv("WATCHDOG_PID");
    CHECK(elms_watchdog_interval_ms() == 0);

    setenv("WATCHDOG_USEC", "30000000", 1);
    CHECK(elms_watchdog_interval_ms() == 15000);

    char mypid[32];
    snprintf(mypid, sizeof(mypid), "%d", (int)getpid());
    setenv("WATCHDOG_PID", mypid, 1);
    CHECK(elms_watchdog_interval_ms() == 15000);

    setenv("WATCHDOG_PID", "99999999", 1);
    CHECK(elms_watchdog_interval_ms() == 0);
    unsetenv("WATCHDOG_USEC");
    unsetenv("WATCHDOG_PID");

    /* 5. Pure certificate expiry days_left helper */
    time_t base = 1700000000;
    CHECK(elms_days_left(base + 10 * 86400 + 500, base) == 10);
    CHECK(elms_days_left(base - 10, base) == 0);
    CHECK(elms_tls_cert_days_left("/nonexistent/cert.pem", base) == -1);

    T_DONE("test_notify");
}
