#define _GNU_SOURCE

#include "elms_agent.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/timerfd.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include "elms_audit.h"
#include "elms_auth.h"
#include "elms_json.h"
#include "elms_tls.h"
#include "elms_network.h"
#include "elms_process.h"
#include "elms_server.h"
#include "elms_service.h"
#include "elms_system.h"

#define LOG_CAP            256
#define RESP_MAX           (200 * 1024)
#define MAX_IFS            32
#define MAX_PROCS          4096
#define PROC_LIMIT_DEFAULT 200
#define PROC_LIMIT_MAX     1000
#define REQ_TOKENS         32
#define HYSTERESIS         0.95

typedef struct {
    uint32_t id;
    time_t   ts;
    char     sev[9], src[8], msg[120];
} log_entry_t;

typedef struct { double warn; int above, active; } thresh_t;
typedef struct { char name[ELMS_IFNAME_MAX]; int up, running; } ifstate_t;

typedef struct {
    int       authed;
    long long connect_ms;
    char      client_name[32];
} client_auth_t;

struct elms_agent {
    elms_config_t       cfg;
    elms_loop_t        *loop;
    elms_tls_ctx_t     *tls_ctx;
    elms_audit_t       *audit;
    elms_server_t      *srv;
    int                 tfd, nlfd;
    elms_watch_t       *tw, *nw;
    long long           start_ms;
    elms_svc_rule_t     rules[ELMS_CFG_MAX_SERVICES];
    int                 have_snap, sample_failed;
    elms_sys_snapshot_t snap;
    thresh_t            th_cpu, th_mem, th_disk[ELMS_CFG_MAX_MOUNTS];
    log_entry_t         ring[LOG_CAP];
    uint32_t            next_id;
    ifstate_t           ifs[MAX_IFS];
    int                 n_ifs;
};

static char g_resp[RESP_MAX];                   /* one reply at a time: single thread */
static elms_proc_info_t g_procs[MAX_PROCS];
static int g_sort;                              /* 0 pid, 1 rss, 2 cpu */

/* ---------------- log ring and events ---------------- */

static void write_entry(elms_jw_t *w, const log_entry_t *e)
{
    elms_jw_obj_begin(w);
    elms_jw_kuint(w, "id", e->id);
    elms_jw_kint(w, "ts", (long long)e->ts);
    elms_jw_kstr(w, "severity", e->sev);
    elms_jw_kstr(w, "source", e->src);
    elms_jw_kstr(w, "msg", e->msg);
    elms_jw_obj_end(w);
}

static void logv(elms_agent_t *a, const char *sev, const char *src, int bcast,
                 const char *fmt, va_list ap)
{
    log_entry_t *e = &a->ring[(a->next_id - 1) % LOG_CAP];

    memset(e, 0, sizeof(*e));
    e->id = a->next_id++;
    e->ts = time(NULL);
    snprintf(e->sev, sizeof(e->sev), "%s", sev);
    snprintf(e->src, sizeof(e->src), "%s", src);
    vsnprintf(e->msg, sizeof(e->msg), fmt, ap);
    fprintf(stderr, "[%s] %s: %s\n", e->sev, e->src, e->msg);     /* journald picks this up */

    if (bcast && a->srv != NULL) {
        char buf[512];
        elms_jw_t w;

        elms_jw_init(&w, buf, sizeof(buf));
        write_entry(&w, e);
        int n = elms_jw_finish(&w);
        if (n > 0)
            elms_server_broadcast(a->srv, ELMS_MSG_EVENT, 0, 0, buf, (uint32_t)n);
    }
}

static void logf_(elms_agent_t *a, const char *sev, const char *src, int bcast,
                  const char *fmt, ...) __attribute__((format(printf, 5, 6)));

static void logf_(elms_agent_t *a, const char *sev, const char *src, int bcast,
                  const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    logv(a, sev, src, bcast, fmt, ap);
    va_end(ap);
}

void elms_agent_log(elms_agent_t *a, const char *sev, const char *src, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    logv(a, sev, src, 1, fmt, ap);
    va_end(ap);
}

/* ---------------- reply helpers ---------------- */

static void send_error(elms_client_t *c, uint32_t id, const char *code, const char *msg)
{
    char buf[256];
    elms_jw_t w;

    elms_jw_init(&w, buf, sizeof(buf));
    elms_jw_obj_begin(&w);
    elms_jw_kstr(&w, "code", code);
    elms_jw_kstr(&w, "message", msg);
    elms_jw_obj_end(&w);
    int n = elms_jw_finish(&w);
    if (n > 0)
        elms_client_send(c, ELMS_MSG_ERROR, ELMS_FLAG_RESPONSE, id, buf, (uint32_t)n);
}

static void bad(elms_client_t *c, const elms_msg_t *m, const char *why)
{
    send_error(c, m->request_id, "bad_request", why);
}

static void send_json(elms_client_t *c, uint32_t id, uint8_t type, elms_jw_t *w)
{
    int n = elms_jw_finish(w);
    if (n < 0)
        send_error(c, id, "too_large", "reply does not fit");
    else
        elms_client_send(c, type, ELMS_FLAG_RESPONSE, id, w->buf, (uint32_t)n);
}

/* Optional request object. 0 = ok (*n == 0 when the payload is empty), -1 = invalid. */
static int parse_req(const elms_msg_t *m, elms_jtok_t *tk, int *n)
{
    *n = 0;
    if (m->payload_len == 0)
        return 0;
    int r = elms_json_parse((const char *)m->payload, m->payload_len, tk, REQ_TOKENS);
    if (r < 1 || tk[0].type != ELMS_JT_OBJ)
        return -1;
    *n = r;
    return 0;
}

static void sanitize(char *s)
{
    for (; *s != '\0'; s++)
        if ((unsigned char)*s < 0x20 || (unsigned char)*s >= 0x7F)
            *s = '?';
}

/* ---------------- request handlers ---------------- */

static int call_helper(const char *sock_path, const char *svc, const char *act,
                       char *state_out, size_t state_cap, char *err_code, size_t code_cap)
{
    int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return -1;

    struct timeval tv = { .tv_sec = 4, .tv_usec = 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", sock_path);

    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        close(fd);
        return -1;
    }

    char req[160], resp[256];
    elms_jw_t w;
    elms_jw_init(&w, req, sizeof(req));
    elms_jw_obj_begin(&w);
    elms_jw_kstr(&w, "service", svc);
    elms_jw_kstr(&w, "action", act);
    elms_jw_obj_end(&w);
    int qn = elms_jw_finish(&w);
    if (qn <= 0 || send(fd, req, (size_t)qn, MSG_NOSIGNAL) != qn) {
        close(fd);
        return -1;
    }

    ssize_t rn = recv(fd, resp, sizeof(resp) - 1, 0);
    close(fd);
    if (rn <= 0)
        return -1;
    resp[rn] = '\0';

    elms_jtok_t tk[16];
    int nt = elms_json_parse(resp, (size_t)rn, tk, 16);
    int ok = 0, vok = (nt >= 1) ? elms_json_get(resp, tk, 0, "ok") : -1;
    if (vok < 0 || elms_json_bool(resp, tk, vok, &ok) != 0)
        return -1;
    if (ok) {
        int vst = elms_json_get(resp, tk, 0, "state");
        if (vst < 0 || elms_json_str(resp, tk, vst, state_out, state_cap) != 0)
            snprintf(state_out, state_cap, "unknown");
        return 0;
    }
    int vc = elms_json_get(resp, tk, 0, "code");
    if (vc < 0 || elms_json_str(resp, tk, vc, err_code, code_cap) != 0)
        snprintf(err_code, code_cap, "failed");
    return 1;
}

static void h_auth(elms_agent_t *a, elms_client_t *c, const elms_msg_t *m)
{
    client_auth_t *ca = elms_client_user(c);
    elms_jtok_t tk[16];
    const char *s = (const char *)m->payload;
    char tok[132], cli[32] = "cli";
    int nt, vt;

    if (parse_req(m, tk, &nt) != 0 || nt == 0 ||
        (vt = elms_json_get(s, tk, 0, "token")) < 0 ||
        elms_json_str(s, tk, vt, tok, sizeof(tok)) != 0) {
        send_error(c, m->request_id, "bad_request", "need {\"token\":\"..\"}");
        return;
    }
    int vc = elms_json_get(s, tk, 0, "client");
    if (vc >= 0 && elms_json_str(s, tk, vc, cli, sizeof(cli)) == 0)
        sanitize(cli);

    if (!elms_auth_verify_token(a->cfg.auth_token, tok)) {
        elms_audit_write(a->audit, 1, elms_client_peer(c), cli, "auth", "invalid token", "denied");
        logf_(a, "warning", "agent", 0, "authentication failed from %s", elms_client_peer(c));
        send_error(c, m->request_id, "unauthorized", "invalid token");
        elms_client_close(c);
        return;
    }

    if (ca != NULL) {
        ca->authed = 1;
        snprintf(ca->client_name, sizeof(ca->client_name), "%s", cli);
    }
    elms_audit_write(a->audit, 0, elms_client_peer(c), cli, "auth", "token verified", "ok");

    elms_jw_t w;
    elms_jw_init(&w, g_resp, sizeof(g_resp));
    elms_jw_obj_begin(&w);
    elms_jw_kbool(&w, "authenticated", 1);
    elms_jw_kstr(&w, "device_id", a->cfg.device_id);
    elms_jw_obj_end(&w);
    send_json(c, m->request_id, ELMS_MSG_AUTH, &w);
}

static void h_hello(elms_agent_t *a, elms_client_t *c, uint32_t id)
{
    elms_jw_t w;

    elms_jw_init(&w, g_resp, sizeof(g_resp));
    elms_jw_obj_begin(&w);
    elms_jw_kstr(&w, "device_id", a->cfg.device_id);
    elms_jw_kstr(&w, "agent", ELMS_AGENT_VERSION);
    elms_jw_kint(&w, "proto", ELMS_PROTO_VERSION);
    elms_jw_kint(&w, "uptime_s", (elms_now_ms() - a->start_ms) / 1000);
    elms_jw_obj_end(&w);
    send_json(c, id, ELMS_MSG_HELLO_ACK, &w);
}

static void h_sysinfo(elms_agent_t *a, elms_client_t *c, uint32_t id)
{
    elms_jw_t w;

    if (!a->have_snap && elms_sys_sample(&a->snap) == 0)
        a->have_snap = 1;
    if (!a->have_snap) {
        send_error(c, id, "internal", "cannot read system statistics");
        return;
    }

    elms_jw_init(&w, g_resp, sizeof(g_resp));
    elms_jw_obj_begin(&w);
    elms_jw_kdbl(&w, "cpu_percent", a->snap.cpu_percent, 1);
    elms_jw_kdbl(&w, "mem_percent", a->snap.mem_percent, 1);
    elms_jw_kuint(&w, "uptime_s", a->snap.uptime_sec);
    elms_jw_key(&w, "load");
    elms_jw_arr_begin(&w);
    elms_jw_dbl(&w, a->snap.load1, 2);
    elms_jw_dbl(&w, a->snap.load5, 2);
    elms_jw_dbl(&w, a->snap.load15, 2);
    elms_jw_arr_end(&w);
    elms_jw_kdbl(&w, "temp_c", a->snap.temp_c, 1);          /* null if unsupported */
    elms_jw_key(&w, "disk");
    elms_jw_arr_begin(&w);
    for (int i = 0; i < a->cfg.n_mounts; i++) {
        elms_disk_t d;
        if (elms_sys_disk_usage(a->cfg.mounts[i], &d) != 0)
            continue;
        elms_jw_obj_begin(&w);
        elms_jw_kstr(&w, "mount", a->cfg.mounts[i]);
        elms_jw_kuint(&w, "total_bytes", d.total_bytes);
        elms_jw_kuint(&w, "used_bytes", d.used_bytes);
        elms_jw_kdbl(&w, "used_percent", d.used_percent, 1);
        elms_jw_obj_end(&w);
    }
    elms_jw_arr_end(&w);
    elms_jw_obj_end(&w);
    send_json(c, id, ELMS_MSG_GET_SYSINFO, &w);
}

static void h_network(elms_client_t *c, uint32_t id)
{
    elms_net_iface_t ifs[MAX_IFS];
    size_t n = 0;
    elms_jw_t w;

    if (elms_net_list(ifs, MAX_IFS, &n) != 0) {
        send_error(c, id, "internal", "cannot list interfaces");
        return;
    }
    elms_jw_init(&w, g_resp, sizeof(g_resp));
    elms_jw_obj_begin(&w);
    elms_jw_key(&w, "interfaces");
    elms_jw_arr_begin(&w);
    for (size_t i = 0; i < n; i++) {
        elms_jw_obj_begin(&w);
        elms_jw_kstr(&w, "name", ifs[i].name);
        elms_jw_kstr(&w, "mac", ifs[i].mac);
        elms_jw_kstr(&w, "ipv4", ifs[i].ipv4);
        elms_jw_kbool(&w, "up", ifs[i].is_up);
        elms_jw_kbool(&w, "running", ifs[i].is_running);
        elms_jw_kuint(&w, "rx_bytes", ifs[i].rx_bytes);
        elms_jw_kuint(&w, "tx_bytes", ifs[i].tx_bytes);
        elms_jw_obj_end(&w);
    }
    elms_jw_arr_end(&w);
    elms_jw_obj_end(&w);
    send_json(c, id, ELMS_MSG_GET_NETWORK, &w);
}

static int cmp_proc(const void *x, const void *y)
{
    const elms_proc_info_t *p = x, *q = y;

    if (g_sort == 1 && p->rss_kb != q->rss_kb)
        return (p->rss_kb < q->rss_kb) ? 1 : -1;
    if (g_sort == 2 && p->cpu_seconds != q->cpu_seconds)
        return (p->cpu_seconds < q->cpu_seconds) ? 1 : -1;
    return (p->pid > q->pid) - (p->pid < q->pid);
}

static void h_processes(elms_client_t *c, const elms_msg_t *m)
{
    elms_jtok_t tk[REQ_TOKENS];
    const char *s = (const char *)m->payload;
    char filter[32] = "", sort[8] = "pid";
    long long limit = PROC_LIMIT_DEFAULT;
    int nt, v;

    if (parse_req(m, tk, &nt) != 0) {
        bad(c, m, "payload is not a valid JSON object");
        return;
    }
    if (nt > 0) {
        if ((v = elms_json_get(s, tk, 0, "filter")) >= 0 &&
            elms_json_str(s, tk, v, filter, sizeof(filter)) != 0) {
            bad(c, m, "filter must be a string of at most 31 characters");
            return;
        }
        if ((v = elms_json_get(s, tk, 0, "limit")) >= 0 &&
            (elms_json_int(s, tk, v, &limit) != 0 || limit < 1 || limit > PROC_LIMIT_MAX)) {
            bad(c, m, "limit must be an integer 1..1000");
            return;
        }
        if ((v = elms_json_get(s, tk, 0, "sort")) >= 0 &&
            elms_json_str(s, tk, v, sort, sizeof(sort)) != 0) {
            bad(c, m, "sort must be pid, rss or cpu");
            return;
        }
    }
    if      (strcmp(sort, "pid") == 0) g_sort = 0;
    else if (strcmp(sort, "rss") == 0) g_sort = 1;
    else if (strcmp(sort, "cpu") == 0) g_sort = 2;
    else {
        bad(c, m, "sort must be pid, rss or cpu");
        return;
    }

    size_t n = 0, kept = 0;
    if (elms_proc_list(g_procs, MAX_PROCS, &n) != 0) {
        send_error(c, m->request_id, "internal", "cannot list processes");
        return;
    }
    for (size_t i = 0; i < n; i++)
        if (filter[0] == '\0' || strstr(g_procs[i].name, filter) != NULL)
            g_procs[kept++] = g_procs[i];
    qsort(g_procs, kept, sizeof(g_procs[0]), cmp_proc);

    elms_jw_t w;
    size_t shown = 0;

    elms_jw_init(&w, g_resp, sizeof(g_resp));
    elms_jw_obj_begin(&w);
    elms_jw_key(&w, "processes");
    elms_jw_arr_begin(&w);
    for (; shown < kept && shown < (size_t)limit; shown++) {
        const elms_proc_info_t *p = &g_procs[shown];
        char st[2] = { p->state, '\0' };

        if (elms_jw_room(&w) < 512)             /* keep space to close the document */
            break;
        elms_jw_obj_begin(&w);
        elms_jw_kint(&w, "pid", p->pid);
        elms_jw_kint(&w, "ppid", p->ppid);
        elms_jw_kstr(&w, "state", st);
        elms_jw_kstr(&w, "name", p->name);
        elms_jw_kuint(&w, "rss_kb", p->rss_kb);
        elms_jw_kdbl(&w, "cpu_s", p->cpu_seconds, 2);
        elms_jw_obj_end(&w);
    }
    elms_jw_arr_end(&w);
    elms_jw_kuint(&w, "count", shown);
    elms_jw_kuint(&w, "total", kept);
    elms_jw_kbool(&w, "truncated", shown < kept);
    elms_jw_obj_end(&w);
    send_json(c, m->request_id, ELMS_MSG_GET_PROCESSES, &w);
}

static void h_services(elms_agent_t *a, elms_client_t *c, uint32_t id)
{
    elms_jw_t w;
    int en = a->cfg.allow_service_actions;

    elms_jw_init(&w, g_resp, sizeof(g_resp));
    elms_jw_obj_begin(&w);
    elms_jw_key(&w, "services");
    elms_jw_arr_begin(&w);
    for (int i = 0; i < a->cfg.n_services; i++) {
        elms_svc_state_t st = ELMS_SVC_UNKNOWN;
        const char *state = "unknown";
        int rc = elms_svc_status(a->rules[i].name, &st);   /* may block: see known limits */

        if (rc == ELMS_SVC_OK)
            state = elms_svc_state_str(st);
        else if (rc == ELMS_SVC_ERR)
            state = "error";
        elms_jw_obj_begin(&w);
        elms_jw_kstr(&w, "name", a->rules[i].name);
        elms_jw_kstr(&w, "state", state);
        elms_jw_kbool(&w, "can_start", en && (a->rules[i].allowed & ELMS_SVC_ALLOW_START));
        elms_jw_kbool(&w, "can_stop", en && (a->rules[i].allowed & ELMS_SVC_ALLOW_STOP));
        elms_jw_kbool(&w, "can_restart", en && (a->rules[i].allowed & ELMS_SVC_ALLOW_RESTART));
        elms_jw_obj_end(&w);
    }
    elms_jw_arr_end(&w);
    elms_jw_kbool(&w, "actions_enabled", en);
    elms_jw_obj_end(&w);
    send_json(c, id, ELMS_MSG_GET_SERVICES, &w);
}

static void h_action(elms_agent_t *a, elms_client_t *c, const elms_msg_t *m)
{
    elms_jtok_t tk[REQ_TOKENS];
    const char *s = (const char *)m->payload;
    char svc[64], act[16];
    int nt, v1 = -1, v2 = -1;

    if (parse_req(m, tk, &nt) != 0 || nt == 0 ||
        (v1 = elms_json_get(s, tk, 0, "service")) < 0 ||
        elms_json_str(s, tk, v1, svc, sizeof(svc)) != 0 ||
        (v2 = elms_json_get(s, tk, 0, "action")) < 0 ||
        elms_json_str(s, tk, v2, act, sizeof(act)) != 0) {
        bad(c, m, "need {\"service\":\"..\",\"action\":\"..\"}");
        return;
    }
    sanitize(svc);                              /* these strings reach the log */
    sanitize(act);

    client_auth_t *ca = elms_client_user(c);
    const char *cname = (ca && ca->client_name[0]) ? ca->client_name : "-";
    const char *result = "failed";
    char st_buf[32] = "unknown";

    if (strcmp(act, "start") != 0 && strcmp(act, "stop") != 0 && strcmp(act, "restart") != 0) {
        bad(c, m, "action must be start, stop or restart");
        return;
    }

    if (!a->cfg.allow_service_actions) {
        result = "disabled";
    } else if (a->cfg.helper_sock[0] == '\0') {
        result = "helper_unavailable";
    } else {
        char detail_pre[96];
        snprintf(detail_pre, sizeof(detail_pre), "%s %s", act, svc);
        if (a->audit != NULL &&
            elms_audit_write(a->audit, 1, elms_client_peer(c), cname, "agent_intent", detail_pre, "pending") != 0) {
            send_error(c, m->request_id, "audit_failed", "audit log write failed; refusing action");
            return;
        }
        char ecode[32] = "failed";
        int hrc = call_helper(a->cfg.helper_sock, svc, act, st_buf, sizeof(st_buf), ecode, sizeof(ecode));
        if (hrc == 0) {
            result = "ok";
        } else if (hrc == 1) {
            snprintf(st_buf, sizeof(st_buf), "%s", ecode);
            result = st_buf;
        } else {
            result = "helper_unavailable";
        }
    }

    int ok = (strcmp(result, "ok") == 0);
    char detail[96];
    snprintf(detail, sizeof(detail), "%s %s", act, svc);
    if (a->audit != NULL &&
        elms_audit_write(a->audit, 1, elms_client_peer(c), cname, "service_action", detail, result) != 0) {
        send_error(c, m->request_id, "audit_failed", "audit log write failed");
        return;
    }
    logf_(a, ok ? "info" : "warning", "svc", 1, "%s: %s %s -> %s",
          elms_client_peer(c), act, svc, result);

    if (!ok) {
        const char *msg = strcmp(result, "disabled") == 0 ? "service actions are disabled on this agent"
                        : strcmp(result, "denied") == 0   ? "not permitted for this service"
                        :                                   "service action failed";
        send_error(c, m->request_id, result, msg);
        return;
    }

    elms_jw_t w;
    elms_jw_init(&w, g_resp, sizeof(g_resp));
    elms_jw_obj_begin(&w);
    elms_jw_kstr(&w, "service", svc);
    elms_jw_kstr(&w, "action", act);
    elms_jw_kstr(&w, "result", "ok");
    elms_jw_kstr(&w, "state", st_buf);
    elms_jw_obj_end(&w);
    send_json(c, m->request_id, ELMS_MSG_SERVICE_ACTION, &w);
}

static void h_logs(elms_agent_t *a, elms_client_t *c, const elms_msg_t *m)
{
    elms_jtok_t tk[REQ_TOKENS];
    const char *s = (const char *)m->payload;
    long long since = 0, limit = 100;
    int nt, v;

    if (parse_req(m, tk, &nt) != 0) {
        bad(c, m, "payload is not a valid JSON object");
        return;
    }
    if (nt > 0) {
        if ((v = elms_json_get(s, tk, 0, "since_id")) >= 0 &&
            (elms_json_int(s, tk, v, &since) != 0 || since < 0)) {
            bad(c, m, "since_id must be an integer >= 0");
            return;
        }
        if ((v = elms_json_get(s, tk, 0, "limit")) >= 0 &&
            (elms_json_int(s, tk, v, &limit) != 0 || limit < 1 || limit > LOG_CAP)) {
            bad(c, m, "limit must be an integer 1..256");
            return;
        }
    }

    uint64_t last  = a->next_id - 1;
    uint64_t first = (last > LOG_CAP) ? last - LOG_CAP + 1 : 1;
    uint64_t from  = (uint64_t)since + 1;
    if (from < first)
        from = first;
    uint64_t count = (from <= last) ? last - from + 1 : 0;
    if (count > (uint64_t)limit) {
        from += count - (uint64_t)limit;
        count = (uint64_t)limit;
    }

    elms_jw_t w;
    elms_jw_init(&w, g_resp, sizeof(g_resp));
    elms_jw_obj_begin(&w);
    elms_jw_key(&w, "entries");
    elms_jw_arr_begin(&w);
    for (uint64_t id = from; id < from + count; id++)
        write_entry(&w, &a->ring[(id - 1) % LOG_CAP]);
    elms_jw_arr_end(&w);
    elms_jw_kuint(&w, "last_id", last);
    elms_jw_obj_end(&w);
    send_json(c, m->request_id, ELMS_MSG_GET_LOGS, &w);
}

static void on_message(elms_client_t *c, const elms_msg_t *m, void *arg)
{
    elms_agent_t *a = arg;
    client_auth_t *ca = elms_client_user(c);

    if (m->flags & ELMS_FLAG_RESPONSE)
        return;                                 /* controllers only send requests */
    if (m->type == ELMS_MSG_AUTH) {
        if (a->cfg.auth_token[0] == '\0') {
            send_error(c, m->request_id, "unknown_type", "authentication not configured");
            return;
        }
        if (ca != NULL && ca->authed) {
            send_error(c, m->request_id, "bad_request", "already authenticated");
            return;
        }
        h_auth(a, c, m);
        return;
    }
    if (a->cfg.auth_token[0] != '\0' && (ca == NULL || !ca->authed)) {
        elms_audit_write(a->audit, 1, elms_client_peer(c), "-", "unauthenticated_req", "blocked", "denied");
        send_error(c, m->request_id, "unauthorized", "authenticate first");
        elms_client_close(c);
        return;
    }
    switch (m->type) {
    case ELMS_MSG_HELLO:          h_hello(a, c, m->request_id);    break;
    case ELMS_MSG_GET_SYSINFO:    h_sysinfo(a, c, m->request_id);  break;
    case ELMS_MSG_GET_NETWORK:    h_network(c, m->request_id);     break;
    case ELMS_MSG_GET_PROCESSES:  h_processes(c, m);               break;
    case ELMS_MSG_GET_SERVICES:   h_services(a, c, m->request_id); break;
    case ELMS_MSG_SERVICE_ACTION: h_action(a, c, m);               break;
    case ELMS_MSG_GET_LOGS:       h_logs(a, c, m);                 break;
    default:
        send_error(c, m->request_id, "unknown_type", "message type not supported");
    }
}

static void on_connect(elms_client_t *c, void *arg)
{
    elms_agent_t *a = arg;
    client_auth_t *ca = calloc(1, sizeof(*ca));
    if (ca != NULL) {
        ca->connect_ms = elms_now_ms();
        ca->authed = (a->cfg.auth_token[0] == '\0');
        elms_client_set_user(c, ca);
    }
    logf_(arg, "info", "agent", 0, "client %s connected", elms_client_peer(c));
}

static void on_close(elms_client_t *c, elms_close_reason_t why, void *arg)
{
    free(elms_client_user(c));
    elms_client_set_user(c, NULL);
    const char *sev = (why == ELMS_CLOSE_PROTOCOL || why == ELMS_CLOSE_SLOW) ? "warning" : "info";
    logf_(arg, sev, "agent", 0, "client %s closed (%s)", elms_client_peer(c),
          elms_close_reason_str(why));
}

/* ---------------- sampling and thresholds ---------------- */

static void check_thresh(elms_agent_t *a, thresh_t *t, double v, const char *sev,
                         const char *what)
{
    if (v >= t->warn) {
        if (t->above < 1000000)
            t->above++;
        if (!t->active && t->above >= a->cfg.alert_samples) {
            t->active = 1;
            logf_(a, sev, "sys", 1, "%s %.1f%% is at or above %.0f%%", what, v, t->warn);
        }
    } else if (v < t->warn * HYSTERESIS) {
        t->above = 0;
        if (t->active) {
            t->active = 0;
            logf_(a, "info", "sys", 1, "%s back to normal (%.1f%%)", what, v);
        }
    }
}

static void sweep_unauth(elms_client_t *c, void *arg)
{
    elms_agent_t *a = arg;
    client_auth_t *ca = elms_client_user(c);
    if (a->cfg.auth_token[0] != '\0' && ca != NULL && !ca->authed &&
        elms_now_ms() - ca->connect_ms > a->cfg.auth_timeout_ms) {
        if (a->audit != NULL)
            (void)elms_audit_write(a->audit, 1, elms_client_peer(c), "-", "auth_timeout", "timed out", "denied");
        logf_(a, "warning", "agent", 0, "unauthenticated timeout for %s", elms_client_peer(c));
        elms_client_close(c);
    }
}

static void on_sample(int fd, uint32_t ev, void *arg)
{
    elms_agent_t *a = arg;
    uint64_t n;
    ssize_t r = read(fd, &n, sizeof(n));

    (void)ev;
    (void)r;
    elms_server_for_each_client(a->srv, sweep_unauth, a);
    if (elms_sys_sample(&a->snap) != 0) {
        if (!a->sample_failed) {
            a->sample_failed = 1;
            logf_(a, "error", "sys", 1, "cannot read system statistics");
        }
        return;
    }
    a->sample_failed = 0;
    a->have_snap = 1;

    check_thresh(a, &a->th_cpu, a->snap.cpu_percent, "warning", "cpu");
    check_thresh(a, &a->th_mem, a->snap.mem_percent, "warning", "memory");
    for (int i = 0; i < a->cfg.n_mounts; i++) {
        elms_disk_t d;
        char what[80];

        if (elms_sys_disk_usage(a->cfg.mounts[i], &d) != 0)
            continue;
        snprintf(what, sizeof(what), "disk %s", a->cfg.mounts[i]);
        check_thresh(a, &a->th_disk[i], d.used_percent, "critical", what);
    }
}

/* ---------------- network events ---------------- */

static void on_netlink(int fd, uint32_t ev, void *arg);

static const char *link_state(int up, int running)
{
    return !up ? "down" : (!running ? "no-carrier" : "up");
}

static void net_refresh(elms_agent_t *a)
{
    elms_net_iface_t l[MAX_IFS];
    size_t n = 0;

    a->n_ifs = 0;
    if (elms_net_list(l, MAX_IFS, &n) != 0)
        return;
    for (size_t i = 0; i < n; i++) {
        snprintf(a->ifs[i].name, sizeof(a->ifs[i].name), "%s", l[i].name);
        a->ifs[i].up = l[i].is_up;
        a->ifs[i].running = l[i].is_running;
    }
    a->n_ifs = (int)n;
}

static void net_open(elms_agent_t *a)
{
    if (a->nw != NULL) {
        elms_loop_del(a->loop, a->nw);
        a->nw = NULL;
    }
    if (a->nlfd >= 0) {
        close(a->nlfd);
        a->nlfd = -1;
    }
    a->nlfd = elms_net_event_open();
    if (a->nlfd < 0) {
        logf_(a, "error", "net", 1, "cannot listen for network events");
        return;
    }
    a->nw = elms_loop_add(a->loop, a->nlfd, EPOLLIN, on_netlink, a);
    if (a->nw == NULL) {
        close(a->nlfd);
        a->nlfd = -1;
        logf_(a, "error", "net", 1, "cannot watch the network event socket");
    }
}

static void net_event(elms_agent_t *a, const elms_net_event_t *e)
{
    int i;

    for (i = 0; i < a->n_ifs; i++)
        if (strcmp(a->ifs[i].name, e->name) == 0)
            break;
    int known = (i < a->n_ifs);

    switch (e->type) {
    case ELMS_NET_LINK_CHANGED:
        if (!known) {
            if (a->n_ifs < MAX_IFS) {
                i = a->n_ifs++;
                snprintf(a->ifs[i].name, sizeof(a->ifs[i].name), "%s", e->name);
                a->ifs[i].up = e->is_up;
                a->ifs[i].running = e->is_running;
            }
            logf_(a, "info", "net", 1, "interface %s appeared (%s)", e->name,
                  link_state(e->is_up, e->is_running));
        } else if (a->ifs[i].up != e->is_up || a->ifs[i].running != e->is_running) {
            const char *to = link_state(e->is_up, e->is_running);
            logf_(a, strcmp(to, "up") == 0 ? "info" : "warning", "net", 1, "%s: %s -> %s",
                  e->name, link_state(a->ifs[i].up, a->ifs[i].running), to);
            a->ifs[i].up = e->is_up;
            a->ifs[i].running = e->is_running;
        }                                       /* same state again: ignore (counters changed) */
        break;
    case ELMS_NET_LINK_REMOVED:
        if (known)
            a->ifs[i] = a->ifs[--a->n_ifs];
        logf_(a, "warning", "net", 1, "interface %s removed", e->name);
        break;
    case ELMS_NET_ADDR_ADDED:
        logf_(a, "info", "net", 1, "%s: address %s added", e->name, e->ipv4);
        break;
    case ELMS_NET_ADDR_REMOVED:
        logf_(a, "info", "net", 1, "%s: address %s removed", e->name, e->ipv4);
        break;
    }
}

static void on_netlink(int fd, uint32_t ev, void *arg)
{
    elms_agent_t *a = arg;
    elms_net_event_t evs[32];
    size_t n = 0;

    (void)ev;
    if (elms_net_event_read(fd, evs, 32, &n) != 0) {    /* e.g. ENOBUFS: events were lost */
        logf_(a, "warning", "net", 1, "network events were lost, resynchronising");
        net_open(a);
        net_refresh(a);
        return;
    }
    for (size_t i = 0; i < n; i++)
        net_event(a, &evs[i]);
}

/* ---------------- lifecycle ---------------- */

elms_agent_t *elms_agent_create(elms_loop_t *loop, const elms_config_t *cfg)
{
    if (loop == NULL || cfg == NULL)
        return NULL;
    elms_agent_t *a = calloc(1, sizeof(*a));
    if (a == NULL)
        return NULL;

    a->cfg = *cfg;
    a->loop = loop;
    a->next_id = 1;
    a->tfd = a->nlfd = -1;
    a->start_ms = elms_now_ms();

    if (elms_sys_init() != 0)
        goto fail;
    for (int i = 0; i < a->cfg.n_services; i++) {
        unsigned b = a->cfg.svc_allowed[i], bits = 0;

        if (b & ELMS_CFG_SVC_START)   bits |= ELMS_SVC_ALLOW_START;
        if (b & ELMS_CFG_SVC_STOP)    bits |= ELMS_SVC_ALLOW_STOP;
        if (b & ELMS_CFG_SVC_RESTART) bits |= ELMS_SVC_ALLOW_RESTART;
        a->rules[i].name = a->cfg.svc_name[i];
        a->rules[i].allowed = bits;
    }
    if (elms_svc_init(a->rules, (size_t)a->cfg.n_services) != 0)
        goto fail;

    a->th_cpu.warn = a->cfg.cpu_warn;
    a->th_mem.warn = a->cfg.mem_warn;
    for (int i = 0; i < a->cfg.n_mounts; i++)
        a->th_disk[i].warn = a->cfg.disk_crit;

    net_refresh(a);
    net_open(a);                                /* not fatal: the agent still works */

    if (a->cfg.audit_log[0] != '\0')
        a->audit = elms_audit_open(a->cfg.audit_log);
    if (a->cfg.tls_enabled) {
        elms_tls_cfg_t tc = { 1, a->cfg.tls_ca_cert[0] ? a->cfg.tls_ca_cert : NULL,
                              a->cfg.tls_cert_file, a->cfg.tls_key_file,
                              a->cfg.tls_require_client_cert };
        a->tls_ctx = elms_tls_ctx_create(&tc);
        if (a->tls_ctx == NULL)
            goto fail;
    }

    elms_server_cfg_t sc;
    memset(&sc, 0, sizeof(sc));
    sc.bind_ip = a->cfg.bind_ip[0] ? a->cfg.bind_ip : NULL;
    sc.port = a->cfg.port;
    sc.max_clients = a->cfg.max_clients;
    sc.max_request_payload = 4096;
    sc.idle_timeout_ms = a->cfg.idle_timeout_ms;
    sc.tls_ctx = a->tls_ctx;
    sc.on_connect = on_connect;
    sc.on_message = on_message;
    sc.on_close = on_close;
    sc.arg = a;
    a->srv = elms_server_create(loop, &sc);
    if (a->srv == NULL)
        goto fail;

    a->tfd = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
    if (a->tfd < 0)
        goto fail;
    struct itimerspec its;
    memset(&its, 0, sizeof(its));
    its.it_interval.tv_sec  = a->cfg.sample_ms / 1000;
    its.it_interval.tv_nsec = (long)(a->cfg.sample_ms % 1000) * 1000000L;
    its.it_value = its.it_interval;
    if (timerfd_settime(a->tfd, 0, &its, NULL) != 0)
        goto fail;
    a->tw = elms_loop_add(loop, a->tfd, EPOLLIN, on_sample, a);
    if (a->tw == NULL)
        goto fail;

    logf_(a, "info", "agent", 1, "agent %s started as %s on port %d",
          ELMS_AGENT_VERSION, a->cfg.device_id, elms_server_port(a->srv));
    return a;

fail:
    elms_agent_destroy(a);
    return NULL;
}

void elms_agent_destroy(elms_agent_t *a)
{
    if (a == NULL)
        return;
    elms_server_destroy(a->srv);                /* closes the clients first */
    a->srv = NULL;
    elms_tls_ctx_destroy(a->tls_ctx);
    elms_audit_close(a->audit);
    if (a->tw != NULL)
        elms_loop_del(a->loop, a->tw);
    if (a->tfd >= 0)
        close(a->tfd);
    if (a->nw != NULL)
        elms_loop_del(a->loop, a->nw);
    if (a->nlfd >= 0)
        close(a->nlfd);
    free(a);
}

int elms_agent_port(const elms_agent_t *a)
{
    return elms_server_port(a->srv);
}

void elms_agent_reopen_audit(elms_agent_t *a)
{
    if (a != NULL && a->audit != NULL)
        (void)elms_audit_reopen(a->audit);
}
