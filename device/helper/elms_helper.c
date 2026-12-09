#define _GNU_SOURCE

#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <poll.h>
#include <pwd.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "elms_audit.h"
#include "elms_config.h"
#include "elms_diag.h"
#include "elms_json.h"
#include "elms_service.h"

#define HELPER_MAX_REQ   1024
#define HELPER_MAX_REPLY (200 * 1024)

static volatile sig_atomic_t g_stop;
static volatile sig_atomic_t g_reopen;

static void on_sig(int sig)
{
    if (sig == SIGHUP)
        g_reopen = 1;
    else
        g_stop = 1;
}

static long long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void send_buf(int fd, const char *buf, size_t len)
{
    if (len > 0)
        (void)send(fd, buf, len, MSG_NOSIGNAL);
}

static void reply_err(int fd, const char *code, const char *msg)
{
    char buf[384];
    elms_jw_t w;
    elms_jw_init(&w, buf, sizeof(buf));
    elms_jw_obj_begin(&w);
    elms_jw_kbool(&w, "ok", 0);
    elms_jw_kstr(&w, "code", code);
    elms_jw_kstr(&w, "message", msg);
    elms_jw_obj_end(&w);
    int n = elms_jw_finish(&w);
    if (n > 0)
        send_buf(fd, buf, (size_t)n);
}

static void reply_svc_ok(int fd, const char *state)
{
    char buf[256];
    elms_jw_t w;
    elms_jw_init(&w, buf, sizeof(buf));
    elms_jw_obj_begin(&w);
    elms_jw_kbool(&w, "ok", 1);
    elms_jw_kstr(&w, "state", state);
    elms_jw_obj_end(&w);
    int n = elms_jw_finish(&w);
    if (n > 0)
        send_buf(fd, buf, (size_t)n);
}

static int audit_req(elms_audit_t *au, const char *peer, const char *event,
                     const char *detail, const char *result)
{
    if (au == NULL)
        return 0;
    return elms_audit_write(au, 1, peer, "elms-helper", event, detail, result);
}

/* ---------------- diagnostic command runner ---------------- */

static const char *resolve_exe(const elms_diag_entry_t *ent)
{
    for (int i = 0; i < 5 && ent->exe[i] != NULL; i++) {
        if (access(ent->exe[i], X_OK) == 0)
            return ent->exe[i];
    }
    return NULL;
}

static void run_diag_cmd(int fd, const elms_diag_entry_t *ent)
{
    static char reply_buf[HELPER_MAX_REPLY];
    static char out_buf[32768 + 1];

    const char *exe = resolve_exe(ent);
    if (exe == NULL) {
        elms_jw_t w;
        elms_jw_init(&w, reply_buf, sizeof(reply_buf));
        elms_jw_obj_begin(&w);
        elms_jw_kbool(&w, "ok", 1);
        elms_jw_kstr(&w, "name", ent->name);
        elms_jw_kint(&w, "exit", 127);
        elms_jw_kint(&w, "signal", 0);
        elms_jw_kbool(&w, "timed_out", 0);
        elms_jw_kbool(&w, "truncated", 0);
        elms_jw_kint(&w, "bytes", 0);
        elms_jw_kstr(&w, "output", "not installed");
        elms_jw_obj_end(&w);
        int n = elms_jw_finish(&w);
        if (n > 0)
            send_buf(fd, reply_buf, (size_t)n);
        return;
    }

    int pfd[2];
    if (pipe2(pfd, O_CLOEXEC) != 0) {
        reply_err(fd, "failed", "pipe failed");
        return;
    }

    fflush(NULL);
    pid_t pid = fork();
    if (pid < 0) {
        close(pfd[0]);
        close(pfd[1]);
        reply_err(fd, "failed", "fork failed");
        return;
    }

    if (pid == 0) {
        (void)setsid();

        sigset_t none;
        sigemptyset(&none);
        sigprocmask(SIG_SETMASK, &none, NULL);

        int nul = open("/dev/null", O_RDONLY);
        if (nul >= 0) {
            dup2(nul, STDIN_FILENO);
            if (nul > 2)
                close(nul);
        }
        dup2(pfd[1], STDOUT_FILENO);
        dup2(pfd[1], STDERR_FILENO);

        for (int f = 3; f < 1024; f++)
            close(f);

        struct rlimit rl;
        rl.rlim_cur = rl.rlim_max = 5;
        (void)setrlimit(RLIMIT_CPU, &rl);
        rl.rlim_cur = rl.rlim_max = 256ULL * 1024ULL * 1024ULL;
        (void)setrlimit(RLIMIT_AS, &rl);
        rl.rlim_cur = rl.rlim_max = 16;
        (void)setrlimit(RLIMIT_NOFILE, &rl);
        rl.rlim_cur = rl.rlim_max = 0;
        (void)setrlimit(RLIMIT_FSIZE, &rl);

        char *const clean_env[] = {
            "PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin",
            "LANG=C.UTF-8",
            "SYSTEMD_PAGER=",
            "SYSTEMD_COLORS=0",
            NULL
        };
        execve(exe, (char *const *)ent->argv, clean_env);
        _exit(127);
    }

    close(pfd[1]);

    size_t cap = ent->max_out;
    if (cap > 32768)
        cap = 32768;

    size_t used = 0;
    int truncated = 0;
    int timed_out = 0;
    long long deadline = now_ms() + (long long)ent->timeout_ms;

    for (;;) {
        long long left = deadline - now_ms();
        if (left <= 0) {
            timed_out = 1;
            break;
        }
        struct pollfd p = { .fd = pfd[0], .events = POLLIN };
        int pr = poll(&p, 1, (int)left);
        if (pr < 0) {
            if (errno == EINTR)
                continue;
            break;
        }
        if (pr == 0) {
            timed_out = 1;
            break;
        }

        char tmp[1024];
        ssize_t r = read(pfd[0], tmp, sizeof(tmp));
        if (r < 0) {
            if (errno == EINTR)
                continue;
            break;
        }
        if (r == 0)
            break;

        size_t chunk = (size_t)r;
        if (!ent->keep_tail) {
            if (used < cap) {
                size_t take = cap - used;
                if (chunk < take)
                    take = chunk;
                else if (chunk > take)
                    truncated = 1;
                memcpy(out_buf + used, tmp, take);
                used += take;
            } else {
                truncated = 1;
            }
        } else {
            if (chunk >= cap) {
                memcpy(out_buf, tmp + (chunk - cap), cap);
                used = cap;
                truncated = 1;
            } else if (used + chunk <= cap) {
                memcpy(out_buf + used, tmp, chunk);
                used += chunk;
            } else {
                size_t drop = (used + chunk) - cap;
                memmove(out_buf, out_buf + drop, used - drop);
                memcpy(out_buf + (used - drop), tmp, chunk);
                used = cap;
                truncated = 1;
            }
        }
    }
    close(pfd[0]);
    out_buf[used] = '\0';

    if (timed_out)
        (void)kill(-pid, SIGKILL);

    int status = 0;
    pid_t w;
    while ((w = waitpid(pid, &status, 0)) < 0 && errno == EINTR)
        ;

    int exit_code = 0;
    int sig_num = 0;
    if (w > 0) {
        if (WIFEXITED(status))
            exit_code = WEXITSTATUS(status);
        else if (WIFSIGNALED(status)) {
            sig_num = WTERMSIG(status);
            exit_code = 128 + sig_num;
        }
    } else {
        exit_code = -1;
    }

    elms_jw_t jw;
    elms_jw_init(&jw, reply_buf, sizeof(reply_buf));
    elms_jw_obj_begin(&jw);
    elms_jw_kbool(&jw, "ok", 1);
    elms_jw_kstr(&jw, "name", ent->name);
    elms_jw_kint(&jw, "exit", exit_code);
    elms_jw_kint(&jw, "signal", sig_num);
    elms_jw_kbool(&jw, "timed_out", timed_out);
    elms_jw_kbool(&jw, "truncated", truncated);
    elms_jw_kuint(&jw, "bytes", (unsigned long long)used);
    elms_jw_kstr(&jw, "output", out_buf);
    elms_jw_obj_end(&jw);
    int n = elms_jw_finish(&jw);
    if (n > 0)
        send_buf(fd, reply_buf, (size_t)n);
    else
        reply_err(fd, "too_large", "diagnostic output exceeded reply buffer");
}

/* ---------------- request dispatch ---------------- */

static void handle_req(int fd, uid_t expected_uid, const elms_config_t *cfg, elms_audit_t *au,
                       const char *buf, size_t len, int truncated)
{
    elms_jtok_t tk[32];
    char peer[64] = "uid=?";

    struct ucred cred;
    socklen_t clen = sizeof(cred);
    if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cred, &clen) != 0) {
        reply_err(fd, "unauthorized", "peer credentials unavailable");
        return;
    }
    snprintf(peer, sizeof(peer), "pid=%d,uid=%u", (int)cred.pid, (unsigned)cred.uid);

    if (cred.uid != expected_uid) {
        (void)audit_req(au, peer, "helper_auth", "uid mismatch", "denied");
        reply_err(fd, "unauthorized", "caller uid not permitted");
        return;
    }

    if (truncated) {
        (void)audit_req(au, peer, "service_action", "oversize request", "rejected");
        reply_err(fd, "bad_request", "message too large");
        return;
    }

    int nt = elms_json_parse(buf, len, tk, 32);
    if (nt < 1 || tk[0].type != ELMS_JT_OBJ) {
        reply_err(fd, "bad_request", "invalid helper request");
        return;
    }

    char op[24] = "service";
    int vop = elms_json_get(buf, tk, 0, "op");
    if (vop >= 0 && elms_json_str(buf, tk, vop, op, sizeof(op)) != 0) {
        reply_err(fd, "bad_request", "invalid op");
        return;
    }

    if (strcmp(op, "version") == 0) {
        char rbuf[256];
        elms_jw_t w;
        elms_jw_init(&w, rbuf, sizeof(rbuf));
        elms_jw_obj_begin(&w);
        elms_jw_kbool(&w, "ok", 1);
        elms_jw_kint(&w, "version", 2);
        elms_jw_key(&w, "caps");
        elms_jw_arr_begin(&w);
        elms_jw_str(&w, "service");
        elms_jw_str(&w, "status");
        elms_jw_str(&w, "diag");
        elms_jw_arr_end(&w);
        elms_jw_obj_end(&w);
        int n = elms_jw_finish(&w);
        if (n > 0)
            send_buf(fd, rbuf, (size_t)n);
        return;
    }

    if (strcmp(op, "status") == 0) {
        int vu = elms_json_get(buf, tk, 0, "units");
        if (vu < 0 || tk[vu].type != ELMS_JT_ARR || tk[vu].size > ELMS_CFG_MAX_SERVICES) {
            reply_err(fd, "bad_request", "invalid units list");
            return;
        }
        char rbuf[1024];
        elms_jw_t w;
        elms_jw_init(&w, rbuf, sizeof(rbuf));
        elms_jw_obj_begin(&w);
        elms_jw_kbool(&w, "ok", 1);
        elms_jw_key(&w, "states");
        elms_jw_obj_begin(&w);

        int idx = vu + 1;
        for (int i = 0; i < tk[vu].size && idx < nt; i++) {
            char unit[64];
            if (elms_json_str(buf, tk, idx, unit, sizeof(unit)) != 0) {
                reply_err(fd, "bad_request", "unit name must be string");
                return;
            }
            elms_svc_state_t st = ELMS_SVC_UNKNOWN;
            int rc = elms_svc_status(unit, &st);
            const char *sstr = (rc == ELMS_SVC_OK) ? elms_svc_state_str(st)
                             : (rc == ELMS_SVC_DENIED) ? "denied" : "unknown";
            elms_jw_kstr(&w, unit, sstr);
            idx = tk[idx].next;
        }
        elms_jw_obj_end(&w);
        elms_jw_obj_end(&w);
        int n = elms_jw_finish(&w);
        if (n > 0)
            send_buf(fd, rbuf, (size_t)n);
        return;
    }

    if (strcmp(op, "diag") == 0) {
        char dname[33];
        int vn = elms_json_get(buf, tk, 0, "name");
        if (vn < 0 || elms_json_str(buf, tk, vn, dname, sizeof(dname)) != 0) {
            reply_err(fd, "bad_request", "missing diagnostic name");
            return;
        }
        const elms_diag_entry_t *ent = elms_diag_find(dname);
        if (ent == NULL) {
            (void)audit_req(au, peer, "diag_run", dname, "not_found");
            reply_err(fd, "not_found", "unknown diagnostic");
            return;
        }
        if (audit_req(au, peer, "diag_intent", dname, "pending") != 0) {
            reply_err(fd, "audit_failed", "audit write failed; diag aborted");
            return;
        }
        run_diag_cmd(fd, ent);
        (void)audit_req(au, peer, "diag_run", dname, "completed");
        return;
    }

    /* Default: "service" operation */
    char svc[64], act[16];
    int v1 = elms_json_get(buf, tk, 0, "service");
    int v2 = elms_json_get(buf, tk, 0, "action");
    if (v1 < 0 || v2 < 0 ||
        elms_json_str(buf, tk, v1, svc, sizeof(svc)) != 0 ||
        elms_json_str(buf, tk, v2, act, sizeof(act)) != 0) {
        reply_err(fd, "bad_request", "invalid helper request");
        return;
    }

    if (!cfg->allow_service_actions) {
        (void)audit_req(au, peer, "service_action", svc, "disabled");
        reply_err(fd, "disabled", "service actions are disabled");
        return;
    }

    int act_id;
    if      (strcmp(act, "start") == 0)   act_id = ELMS_SVC_START;
    else if (strcmp(act, "stop") == 0)    act_id = ELMS_SVC_STOP;
    else if (strcmp(act, "restart") == 0) act_id = ELMS_SVC_RESTART;
    else {
        reply_err(fd, "bad_request", "unknown action");
        return;
    }

    char detail[96];
    snprintf(detail, sizeof(detail), "%s %s", act, svc);

    if (audit_req(au, peer, "service_intent", detail, "pending") != 0) {
        reply_err(fd, "audit_failed", "audit write failed; action aborted");
        return;
    }

    int rc = elms_svc_action(svc, act_id);
    if (rc == ELMS_SVC_DENIED) {
        (void)audit_req(au, peer, "service_action", detail, "denied");
        reply_err(fd, "denied", "not in allowlist");
        return;
    }
    if (rc != ELMS_SVC_OK) {
        (void)audit_req(au, peer, "service_action", detail, "failed");
        reply_err(fd, "failed", "systemctl failed");
        return;
    }

    elms_svc_state_t st = ELMS_SVC_UNKNOWN;
    elms_svc_status(svc, &st);
    const char *st_str = elms_svc_state_str(st);
    if (audit_req(au, peer, "service_action", detail, st_str) != 0) {
        reply_err(fd, "audit_failed", "post-action audit write failed");
        return;
    }
    reply_svc_ok(fd, st_str);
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
        struct pollfd ap = { .fd = lfd, .events = POLLIN };
        int apr = poll(&ap, 1, 200);
        if (apr == 0) continue;
        if (apr < 0) { if (errno == EINTR) continue; break; }
        int cfd = accept4(lfd, NULL, NULL, SOCK_CLOEXEC);
        if (cfd < 0) {
            if (errno == EINTR)
                continue;
            break;
        }
        int sndbuf = 256 * 1024;
        (void)setsockopt(cfd, SOL_SOCKET, SO_SNDBUF, &sndbuf, sizeof(sndbuf));

        char buf[HELPER_MAX_REQ];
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
