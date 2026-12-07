#define _GNU_SOURCE

#include <errno.h>
#include <grp.h>
#include <pwd.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include "elms_audit.h"
#include "elms_config.h"
#include "elms_json.h"
#include "elms_service.h"

static volatile sig_atomic_t g_stop;
static volatile sig_atomic_t g_reopen;

static void on_sig(int sig)
{
    if (sig == SIGHUP)
        g_reopen = 1;
    else
        g_stop = 1;
}

static void reply_json(int fd, int ok, const char *code, const char *state_or_msg)
{
    char buf[256];
    elms_jw_t w;
    elms_jw_init(&w, buf, sizeof(buf));
    elms_jw_obj_begin(&w);
    elms_jw_kbool(&w, "ok", ok);
    if (ok) {
        elms_jw_kstr(&w, "state", state_or_msg);
    } else {
        elms_jw_kstr(&w, "code", code);
        elms_jw_kstr(&w, "message", state_or_msg);
    }
    elms_jw_obj_end(&w);
    int n = elms_jw_finish(&w);
    if (n > 0)
        (void)send(fd, buf, (size_t)n, MSG_NOSIGNAL);
}

static int audit_req(elms_audit_t *au, const char *peer, const char *event,
                     const char *detail, const char *result)
{
    if (au == NULL)
        return 0;
    return elms_audit_write(au, 1, peer, "elms-helper", event, detail, result);
}

static void handle_req(int fd, uid_t expected_uid, const elms_config_t *cfg, elms_audit_t *au,
                       const char *buf, size_t len, int truncated)
{
    elms_jtok_t tk[16];
    char svc[64], act[16], peer[64] = "uid=?";

    struct ucred cred;
    socklen_t clen = sizeof(cred);
    if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cred, &clen) != 0) {
        reply_json(fd, 0, "unauthorized", "peer credentials unavailable");
        return;
    }
    snprintf(peer, sizeof(peer), "pid=%d,uid=%u", (int)cred.pid, (unsigned)cred.uid);

    if (cred.uid != expected_uid) {
        (void)audit_req(au, peer, "helper_auth", "uid mismatch", "denied");
        reply_json(fd, 0, "unauthorized", "caller uid not permitted");
        return;
    }

    if (truncated) {
        (void)audit_req(au, peer, "service_action", "oversize request", "rejected");
        reply_json(fd, 0, "bad_request", "message too large");
        return;
    }

    int nt = elms_json_parse(buf, len, tk, 16);
    int v1 = (nt >= 1) ? elms_json_get(buf, tk, 0, "service") : -1;
    int v2 = (nt >= 1) ? elms_json_get(buf, tk, 0, "action") : -1;
    if (v1 < 0 || v2 < 0 ||
        elms_json_str(buf, tk, v1, svc, sizeof(svc)) != 0 ||
        elms_json_str(buf, tk, v2, act, sizeof(act)) != 0) {
        reply_json(fd, 0, "bad_request", "invalid helper request");
        return;
    }

    if (!cfg->allow_service_actions) {
        (void)audit_req(au, peer, "service_action", svc, "disabled");
        reply_json(fd, 0, "disabled", "service actions are disabled");
        return;
    }

    int act_id;
    if      (strcmp(act, "start") == 0)   act_id = ELMS_SVC_START;
    else if (strcmp(act, "stop") == 0)    act_id = ELMS_SVC_STOP;
    else if (strcmp(act, "restart") == 0) act_id = ELMS_SVC_RESTART;
    else {
        reply_json(fd, 0, "bad_request", "unknown action");
        return;
    }

    char detail[96];
    snprintf(detail, sizeof(detail), "%s %s", act, svc);

    /* Fail closed: intent record MUST persist before executing systemctl */
    if (audit_req(au, peer, "service_intent", detail, "pending") != 0) {
        reply_json(fd, 0, "audit_failed", "audit write failed; action aborted");
        return;
    }

    int rc = elms_svc_action(svc, act_id);
    if (rc == ELMS_SVC_DENIED) {
        (void)audit_req(au, peer, "service_action", detail, "denied");
        reply_json(fd, 0, "denied", "not in allowlist");
        return;
    }
    if (rc != ELMS_SVC_OK) {
        (void)audit_req(au, peer, "service_action", detail, "failed");
        reply_json(fd, 0, "failed", "systemctl failed");
        return;
    }

    elms_svc_state_t st = ELMS_SVC_UNKNOWN;
    elms_svc_status(svc, &st);
    const char *st_str = elms_svc_state_str(st);
    if (audit_req(au, peer, "service_action", detail, st_str) != 0) {
        reply_json(fd, 0, "audit_failed", "post-action audit write failed");
        return;
    }
    reply_json(fd, 1, NULL, st_str);
}

int main(int argc, char *argv[])
{
    const char *cfg_path = "/etc/elms/agent.conf";
    const char *sock_path = "/run/elms/helper.sock";
    const char *audit_path = "/var/log/elms/audit.log";
    int check_only = 0, allow_insecure = 0, uid_override = -1;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--config") == 0 && i + 1 < argc)         cfg_path = argv[++i];
        else if (strcmp(argv[i], "--sock") == 0 && i + 1 < argc)       sock_path = argv[++i];
        else if (strcmp(argv[i], "--audit") == 0 && i + 1 < argc)      audit_path = argv[++i];
        else if (strcmp(argv[i], "--allow-uid") == 0 && i + 1 < argc)  uid_override = atoi(argv[++i]);
        else if (strcmp(argv[i], "--check") == 0)                      check_only = 1;
        else if (strcmp(argv[i], "--allow-insecure-config") == 0)      allow_insecure = 1;
        else {
            fprintf(stderr, "usage: elms-helper [--config FILE] [--sock PATH] [--audit PATH] [--check]\n");
            return 1;
        }
    }

    elms_config_t cfg;
    char err[200];
    if (!allow_insecure && elms_config_check_perms(cfg_path, err, sizeof(err)) != 0) {
        fprintf(stderr, "config error: %s\n", err);
        return 1;
    }
    if (elms_config_load(cfg_path, &cfg, err, sizeof(err)) != 0) {
        fprintf(stderr, "config error: %s\n", err);
        return 1;
    }
    if (check_only) {
        printf("helper config ok: %d service rule(s)\n", cfg.n_services);
        return 0;
    }

    uid_t expected_uid;
    if (uid_override >= 0) {
        expected_uid = (uid_t)uid_override;
    } else {
        struct passwd *pw = getpwnam("elms");
        if (pw == NULL) {
            fprintf(stderr, "user 'elms' not found\n");
            return 1;
        }
        expected_uid = pw->pw_uid;
    }

    elms_svc_rule_t rules[ELMS_CFG_MAX_SERVICES];
    for (int i = 0; i < cfg.n_services; i++) {
        unsigned b = cfg.svc_allowed[i], bits = 0;
        if (b & ELMS_CFG_SVC_START)   bits |= ELMS_SVC_ALLOW_START;
        if (b & ELMS_CFG_SVC_STOP)    bits |= ELMS_SVC_ALLOW_STOP;
        if (b & ELMS_CFG_SVC_RESTART) bits |= ELMS_SVC_ALLOW_RESTART;
        rules[i].name = cfg.svc_name[i];
        rules[i].allowed = bits;
    }
    if (elms_svc_init(rules, (size_t)cfg.n_services) != 0) {
        perror("elms_svc_init");
        return 1;
    }

    elms_audit_t *au = elms_audit_open(audit_path);
    if (audit_path[0] != '\0' && au == NULL) {
        perror("elms_audit_open");
        return 1;
    }

    unlink(sock_path);
    int lfd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    if (lfd < 0) {
        perror("socket");
        return 1;
    }

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    if (strlen(sock_path) >= sizeof(addr.sun_path)) {
        fprintf(stderr, "socket path too long\n");
        return 1;
    }
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", sock_path);

    if (bind(lfd, (struct sockaddr *)&addr, sizeof(addr)) != 0 || listen(lfd, 8) != 0) {
        perror("bind/listen");
        close(lfd);
        return 1;
    }

    struct group *grp = getgrnam("elms");
    if (grp != NULL)
        (void)chown(sock_path, 0, grp->gr_gid);
    chmod(sock_path, 0660);

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_sig;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGHUP, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);

    while (!g_stop) {
        if (g_reopen) {
            g_reopen = 0;
            if (au != NULL)
                (void)elms_audit_reopen(au);
        }
        int cfd = accept4(lfd, NULL, NULL, SOCK_CLOEXEC);
        if (cfd < 0) {
            if (errno == EINTR)
                continue;
            break;
        }
        char buf[256];
        struct iovec iov = { .iov_base = buf, .iov_len = sizeof(buf) - 1 };
        struct msghdr msg;
        memset(&msg, 0, sizeof(msg));
        msg.msg_iov = &iov;
        msg.msg_iovlen = 1;

        ssize_t n = recvmsg(cfd, &msg, 0);
        if (n > 0) {
            buf[n] = '\0';
            handle_req(cfd, expected_uid, &cfg, au, buf, (size_t)n, (msg.msg_flags & MSG_TRUNC) != 0);
        }
        close(cfd);
    }

    close(lfd);
    unlink(sock_path);
    elms_audit_close(au);
    return 0;
}
