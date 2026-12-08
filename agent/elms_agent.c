#define _GNU_SOURCE

#include "elms_agent.h"

#include <errno.h>
#include <ctype.h>
#include <math.h>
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
#include "elms_diag.h"
#include "elms_fault.h"
#include "elms_hcall.h"
#include "elms_hist.h"
#include "elms_notify.h"
#include "elms_recovery.h"
#include "elms_req.h"
#include "elms_roles.h"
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
    int         authed;
    long long   connect_ms;
    char        client_name[32];
    elms_role_t role;
    int         tok_idx;
    char        token_name[ELMS_TOKEN_NAME_MAX + 1];
    uint32_t    gen;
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
    elms_tokens_t       tokens;                 /* n == 0: authentication disabled */
    elms_hist_t        *hist;
    elms_faults_t      *faults;
    unsigned long long  prev_rx, prev_tx;
    long long           prev_ms;
    int                 have_prev, sample_fail_n;
    elms_hcall_t       *hcall;
    elms_rec_t         *rec;
    int                 sup_tfd;
    elms_watch_t       *sup_tw;
    int                 svc_poll_cd;
    int                 status_inflight;
    int                 status_timeouts;
    uint8_t             svc_fail_streak[ELMS_CFG_MAX_SERVICES];
    long long           rec_due_ms[ELMS_CFG_MAX_SERVICES];
    long long           rec_verify_ms[ELMS_CFG_MAX_SERVICES];
    int                 diag_busy;
    int                 helper_down;
    uint32_t            next_client_gen;
    int                 wd_tfd;
    elms_watch_t       *wd_tw;
    int                 wd_status_cd;
    int                 cert_days;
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

/* ---------------- Section 7: roles, history, faults ---------------- */

static uint32_t now_s(void)
{
    return (uint32_t)time(NULL);
}

static const char *sev_name(int s)
{
    static const char *const n[] = { "info", "warning", "error", "critical" };
    return (s >= 0 && s <= 3) ? n[s] : "info";
}

static int sev_from(const char *s)
{
    for (int i = 0; i < 4; i++)
        if (strcmp(s, sev_name(i)) == 0)
            return i;
    return 1;
}

static const char *fstate_name(int s)
{
    switch (s) {
    case ELMS_FS_RECOVERING:       return "recovering";
    case ELMS_FS_RESOLVED:         return "resolved";
    case ELMS_FS_RECOVERY_FAILED:  return "recovery_failed";
    default:                       return "notified";
    }
}

static void fault_hook(const elms_fault_t *f, const char *ev, void *arg)
{
    elms_agent_t *a = arg;
    const char *sev = strcmp(ev, "resolved") == 0 ? "info" : sev_name(f->sev);

    logf_(a, sev, "fault", 1, "fault %s %s: %s", ev, f->key, f->detail);
}

static void f_raise(elms_agent_t *a, const char *key, const char *sev, const char *detail)
{
    (void)elms_fault_raise(a->faults, key, sev_from(sev), detail, now_s());
}

static void f_resolve(elms_agent_t *a, const char *key, const char *detail)
{
    (void)elms_fault_resolve(a->faults, key, detail, now_s());
}

static int net_ignored(const char *n)
{
    return strcmp(n, "lo") == 0 || strncmp(n, "docker", 6) == 0 || strncmp(n, "veth", 4) == 0 ||
           strncmp(n, "virbr", 5) == 0 || strncmp(n, "br-", 3) == 0;
}

/* Returns the index of the matching token entry, or -1. The presented token is not kept. */
static int token_lookup(const elms_agent_t *a, const char *presented)
{
    char lc[65];
    uint8_t raw[32];
    int idx = -1;

    if (strlen(presented) != 64)
        return -1;
    for (int i = 0; i < 64; i++)
        lc[i] = (char)tolower((unsigned char)presented[i]);
    lc[64] = '\0';
    if (elms_hex_decode(lc, 64, raw) == 0)
        idx = elms_tokens_match(&a->tokens, raw);
    explicit_bzero(raw, sizeof(raw));
    explicit_bzero(lc, sizeof(lc));
    return idx;
}

static void audit_who(char *out, size_t cap, const client_auth_t *ca)
{
    snprintf(out, cap, "%s role=%s token=%s",
             (ca && ca->client_name[0]) ? ca->client_name : "-",
             elms_role_name(ca ? ca->role : ELMS_ROLE_NONE),
             (ca && ca->token_name[0]) ? ca->token_name : "-");
}

static void deny_role(elms_agent_t *a, elms_client_t *c, const elms_msg_t *m,
                      const client_auth_t *ca, const char *what)
{
    char who[96];

    audit_who(who, sizeof(who), ca);
    if (m->type == ELMS_MSG_SERVICE_ACTION || m->type == ELMS_MSG_RUN_DIAG)
        (void)elms_audit_write(a->audit, 1, elms_client_peer(c), who, "role_denied", what, "denied");
    logf_(a, "warning", "agent", 0, "forbidden: %s type %d from %s (%s)", what, (int)m->type,
          elms_client_peer(c), who);
    send_error(c, m->request_id, "forbidden", "your role may not do this");
}

static uint16_t x10(double v, double mul)
{
    if (!(v >= 0))
        return 0;
    v *= mul;
    return (uint16_t)(v > 65535.0 ? 65535.0 : v + 0.5);
}

static void hist_push_now(elms_agent_t *a)
{
    elms_hsample_t s;
    elms_net_iface_t l[MAX_IFS];
    size_t n = 0;
    unsigned long long rx = 0, tx = 0;
    long long ms = elms_now_ms();
    elms_disk_t d;

    memset(&s, 0, sizeof(s));
    s.ts = now_s();
    s.cpu_x10 = x10(a->snap.cpu_percent, 10.0);
    s.mem_x10 = x10(a->snap.mem_percent, 10.0);
    s.load_x100 = x10(a->snap.load1, 100.0);
    s.temp_x10 = INT16_MIN;
    if (!isnan(a->snap.temp_c) && a->snap.temp_c > -3000.0 && a->snap.temp_c < 3000.0)
        s.temp_x10 = (int16_t)(a->snap.temp_c * 10.0);
    if (a->cfg.n_mounts > 0 && elms_sys_disk_usage(a->cfg.mounts[0], &d) == 0)
        s.disk_x10 = x10(d.used_percent, 10.0);
    if (elms_net_list(l, MAX_IFS, &n) == 0) {
        for (size_t i = 0; i < n; i++) {
            if (strcmp(l[i].name, "lo") == 0)
                continue;
            rx += (unsigned long long)l[i].rx_bytes;
            tx += (unsigned long long)l[i].tx_bytes;
        }
        if (a->have_prev && ms > a->prev_ms && rx >= a->prev_rx && tx >= a->prev_tx) {
            unsigned long long r = (rx - a->prev_rx) * 1000ULL / (unsigned long long)(ms - a->prev_ms);
            unsigned long long t = (tx - a->prev_tx) * 1000ULL / (unsigned long long)(ms - a->prev_ms);
            s.rx_bps = r > 0xFFFFFFFFULL ? 0xFFFFFFFFu : (uint32_t)r;
            s.tx_bps = t > 0xFFFFFFFFULL ? 0xFFFFFFFFu : (uint32_t)t;
        }
        a->prev_rx = rx;
        a->prev_tx = tx;
        a->prev_ms = ms;
        a->have_prev = 1;
    }
    elms_hist_push(a->hist, &s);
}

static const char *metric_name(elms_hmetric_t m)
{
    static const char *const n[] = { "", "cpu", "mem", "temp", "load", "disk", "rx", "tx" };
    return (m >= ELMS_HM_CPU && m <= ELMS_HM_TX) ? n[m] : "";
}

static void h_history(elms_agent_t *a, elms_client_t *c, const elms_msg_t *m)
{
    static elms_hpoint_t pts[600];
    elms_req_hist_t rq;
    elms_hstats_t st;
    const char *why = "bad request";
    uint32_t now = now_s();

    if (elms_req_hist((const char *)m->payload, m->payload_len, &rq, &why) != 0) {
        bad(c, m, why);
        return;
    }
    int n = elms_hist_query(a->hist, rq.metric, now, rq.last_s, rq.max_points, pts, &st);
    if (n < 0) {
        send_error(c, m->request_id, "internal", "history query failed");
        return;
    }

    elms_jw_t w;
    elms_jw_init(&w, g_resp, sizeof(g_resp));
    elms_jw_obj_begin(&w);
    elms_jw_kstr(&w, "metric", metric_name(rq.metric));
    elms_jw_kstr(&w, "unit", elms_hist_metric_unit(rq.metric));
    elms_jw_kint(&w, "interval_ms", a->cfg.sample_ms);
    elms_jw_kuint(&w, "from_ts", now > rq.last_s ? now - rq.last_s : 0);
    elms_jw_kuint(&w, "to_ts", now);
    elms_jw_kuint(&w, "count", (unsigned long long)n);
    elms_jw_kdbl(&w, "min", st.min, 2);
    elms_jw_kdbl(&w, "max", st.max, 2);
    elms_jw_kdbl(&w, "avg", st.avg, 2);
    elms_jw_kbool(&w, "truncated_range", st.truncated_range);
    elms_jw_key(&w, "points");
    elms_jw_arr_begin(&w);
    for (int i = 0; i < n; i++) {
        elms_jw_arr_begin(&w);
        elms_jw_dbl(&w, (double)pts[i].ts, 0);
        elms_jw_dbl(&w, pts[i].v, 2);
        elms_jw_arr_end(&w);
    }
    elms_jw_arr_end(&w);
    elms_jw_obj_end(&w);
    send_json(c, m->request_id, ELMS_MSG_GET_HISTORY, &w);
}

static void h_faults(elms_agent_t *a, elms_client_t *c, const elms_msg_t *m)
{
    static elms_fault_t fl[100];
    elms_req_faults_t rq;
    const char *why = "bad request";
    int worst = -1;

    if (elms_req_faults((const char *)m->payload, m->payload_len, &rq, &why) != 0) {
        bad(c, m, why);
        return;
    }
    int n = elms_faults_list(a->faults, rq.active, rq.since_id, rq.limit, fl, 100);
    int active = elms_faults_active(a->faults, &worst);
    if (n < 0) {
        send_error(c, m->request_id, "internal", "fault list failed");
        return;
    }

    elms_jw_t w;
    elms_jw_init(&w, g_resp, sizeof(g_resp));
    elms_jw_obj_begin(&w);
    elms_jw_key(&w, "faults");
    elms_jw_arr_begin(&w);
    for (int i = 0; i < n; i++) {
        if (elms_jw_room(&w) < 512)
            break;
        elms_jw_obj_begin(&w);
        elms_jw_kuint(&w, "id", fl[i].id);
        elms_jw_kstr(&w, "key", fl[i].key);
        elms_jw_kstr(&w, "severity", sev_name(fl[i].sev));
        elms_jw_kstr(&w, "state", fstate_name(fl[i].state));
        elms_jw_kuint(&w, "opened_ts", fl[i].opened_ts);
        elms_jw_kuint(&w, "updated_ts", fl[i].updated_ts);
        elms_jw_kuint(&w, "resolved_ts", fl[i].resolved_ts);
        elms_jw_kuint(&w, "count", fl[i].count);
        elms_jw_kstr(&w, "detail", fl[i].detail);
        elms_jw_obj_end(&w);
    }
    elms_jw_arr_end(&w);
    elms_jw_kint(&w, "active_count", active);
    elms_jw_kuint(&w, "last_id", elms_faults_last_id(a->faults));
    elms_jw_obj_end(&w);
    send_json(c, m->request_id, ELMS_MSG_GET_FAULTS, &w);
}

/* ---------------- request handlers ---------------- */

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

    int tidx = token_lookup(a, tok);
    explicit_bzero(tok, sizeof(tok));
    if (tidx < 0) {
        elms_audit_write(a->audit, 1, elms_client_peer(c), cli, "auth", "invalid token", "denied");
        logf_(a, "warning", "agent", 0, "authentication failed from %s", elms_client_peer(c));
        send_error(c, m->request_id, "unauthorized", "invalid token");
        elms_client_close(c);
        return;
    }

    if (ca != NULL) {
        ca->authed = 1;
        snprintf(ca->client_name, sizeof(ca->client_name), "%s", cli);
        ca->role = a->tokens.e[tidx].role;
        ca->tok_idx = tidx;
        snprintf(ca->token_name, sizeof(ca->token_name), "%s", a->tokens.e[tidx].name);
    }
    char who[96];
    audit_who(who, sizeof(who), ca);
    elms_audit_write(a->audit, 0, elms_client_peer(c), who, "auth", "token verified", "ok");

    elms_jw_t w;
    elms_jw_init(&w, g_resp, sizeof(g_resp));
    elms_jw_obj_begin(&w);
    elms_jw_kbool(&w, "authenticated", 1);
    elms_jw_kstr(&w, "role", elms_role_name(a->tokens.e[tidx].role));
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
    {
        client_auth_t *hca = elms_client_user(c);

        elms_jw_kstr(&w, "role", elms_role_name(hca ? hca->role : ELMS_ROLE_NONE));
        elms_jw_kint(&w, "cert_days_left", a->cert_days);
        elms_jw_kint(&w, "faults_active", elms_faults_active(a->faults, NULL));
        elms_jw_key(&w, "caps");
        elms_jw_arr_begin(&w);
        elms_jw_str(&w, "roles");
        elms_jw_str(&w, "history");
        elms_jw_str(&w, "faults");
        elms_jw_str(&w, "diag");
        elms_jw_str(&w, "logs_since");
        elms_jw_str(&w, "reload");
        elms_jw_arr_end(&w);
    }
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

typedef struct {
    elms_agent_t  *a;
    elms_client_t *c;
    uint32_t       client_gen;
    uint32_t       req_id;
    char           peer[64];
    char           who[96];
    char           svc[64];
    char           act[16];
} act_ctx_t;

static void helper_reach_update(elms_agent_t *a, int hcall_status)
{
    if (hcall_status == -3) {
        if (!a->helper_down) {
            a->helper_down = 1;
            f_raise(a, "helper:ipc", "error", "helper socket unreachable");
        }
    } else if (a->helper_down) {
        a->helper_down = 0;
        f_resolve(a, "helper:ipc", "helper reachable again");
    }
}

static void on_action_done(int status, const uint8_t *resp, size_t n, void *arg)
{
    act_ctx_t *ctx = arg;
    elms_agent_t *a = ctx->a;
    const char *result = "failed";
    char st_buf[32] = "unknown";

    helper_reach_update(a, status);

    if (status == 0 && resp != NULL && n > 0) {
        elms_jtok_t tk[16];
        const char *s = (const char *)resp;
        int nt = elms_json_parse(s, n, tk, 16);
        int vok = (nt >= 1) ? elms_json_get(s, tk, 0, "ok") : -1;
        int ok_b = 0;
        if (vok >= 0 && elms_json_bool(s, tk, vok, &ok_b) == 0) {
            if (ok_b) {
                int vst = elms_json_get(s, tk, 0, "state");
                if (vst < 0 || elms_json_str(s, tk, vst, st_buf, sizeof(st_buf)) != 0)
                    snprintf(st_buf, sizeof(st_buf), "unknown");
                result = "ok";
            } else {
                int vc = elms_json_get(s, tk, 0, "code");
                if (vc < 0 || elms_json_str(s, tk, vc, st_buf, sizeof(st_buf)) != 0)
                    snprintf(st_buf, sizeof(st_buf), "failed");
                result = st_buf;
            }
        }
    } else if (status == -2) {
        result = "timeout";
    } else {
        result = "unavailable";
    }

    int ok = (strcmp(result, "ok") == 0);
    char detail[96];
    snprintf(detail, sizeof(detail), "%s %s", ctx->act, ctx->svc);
    int aud_err = 0;
    if (a->audit != NULL &&
        elms_audit_write(a->audit, 1, ctx->peer, ctx->who, "service_action", detail, result) != 0)
        aud_err = 1;

    logf_(a, ok ? "info" : "warning", "svc", 1, "%s: %s %s -> %s",
          ctx->peer, ctx->act, ctx->svc, result);

    client_auth_t *cur = (ctx->c != NULL) ? elms_client_user(ctx->c) : NULL;
    if (cur != NULL && cur->gen == ctx->client_gen) {
        if (aud_err) {
            send_error(ctx->c, ctx->req_id, "audit_failed", "audit log write failed");
        } else if (!ok) {
            const char *msg = strcmp(result, "denied") == 0 ? "not permitted for this service"
                            : strcmp(result, "timeout") == 0 ? "helper timed out"
                            : strcmp(result, "unavailable") == 0 ? "helper unavailable"
                            : "service action failed";
            send_error(ctx->c, ctx->req_id, result, msg);
        } else {
            elms_jw_t w;
            elms_jw_init(&w, g_resp, sizeof(g_resp));
            elms_jw_obj_begin(&w);
            elms_jw_kstr(&w, "service", ctx->svc);
            elms_jw_kstr(&w, "action", ctx->act);
            elms_jw_kstr(&w, "result", "ok");
            elms_jw_kstr(&w, "state", st_buf);
            elms_jw_obj_end(&w);
            send_json(ctx->c, ctx->req_id, ELMS_MSG_SERVICE_ACTION, &w);
        }
    }
    free(ctx);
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
    sanitize(svc);
    sanitize(act);

    client_auth_t *ca = elms_client_user(c);
    char who[96];
    audit_who(who, sizeof(who), ca);

    if (strcmp(act, "start") != 0 && strcmp(act, "stop") != 0 && strcmp(act, "restart") != 0) {
        bad(c, m, "action must be start, stop or restart");
        return;
    }
    {
        int aid = strcmp(act, "start") == 0 ? ELMS_ACT_START :
                  strcmp(act, "stop") == 0  ? ELMS_ACT_STOP : ELMS_ACT_RESTART;
        char what[96];
        if (!elms_role_can_action(ca ? ca->role : ELMS_ROLE_NONE, aid)) {
            snprintf(what, sizeof(what), "%s %s", act, svc);
            deny_role(a, c, m, ca, what);
            return;
        }
    }

    char detail[96];
    snprintf(detail, sizeof(detail), "%s %s", act, svc);

    if (!a->cfg.allow_service_actions) {
        if (a->audit != NULL &&
            elms_audit_write(a->audit, 1, elms_client_peer(c), who, "service_action", detail, "disabled") != 0) {
            send_error(c, m->request_id, "audit_failed", "audit log write failed");
            return;
        }
        logf_(a, "warning", "svc", 1, "%s: %s %s -> disabled", elms_client_peer(c), act, svc);
        send_error(c, m->request_id, "disabled", "service actions are disabled on this agent");
        return;
    }

    if (a->cfg.helper_sock[0] == '\0' || a->hcall == NULL) {
        send_error(c, m->request_id, "unavailable", "helper not configured");
        return;
    }

    if (a->audit != NULL &&
        elms_audit_write(a->audit, 1, elms_client_peer(c), who, "agent_intent", detail, "pending") != 0) {
        send_error(c, m->request_id, "audit_failed", "audit log write failed; refusing action");
        return;
    }

    act_ctx_t *ctx = calloc(1, sizeof(*ctx));
    if (ctx == NULL) {
        send_error(c, m->request_id, "internal", "out of memory");
        return;
    }
    ctx->a = a;
    ctx->c = c;
    ctx->client_gen = ca ? ca->gen : 0;
    ctx->req_id = m->request_id;
    snprintf(ctx->peer, sizeof(ctx->peer), "%s", elms_client_peer(c));
    snprintf(ctx->who, sizeof(ctx->who), "%s", who);
    snprintf(ctx->svc, sizeof(ctx->svc), "%s", svc);
    snprintf(ctx->act, sizeof(ctx->act), "%s", act);

    char req[256];
    elms_jw_t w;
    elms_jw_init(&w, req, sizeof(req));
    elms_jw_obj_begin(&w);
    elms_jw_kstr(&w, "op", "service");
    elms_jw_kstr(&w, "service", svc);
    elms_jw_kstr(&w, "action", act);
    elms_jw_obj_end(&w);
    int rn = elms_jw_finish(&w);

    if (rn <= 0 || elms_hcall_submit(a->hcall, req, (size_t)rn, 17000, on_action_done, ctx) != 0) {
        free(ctx);
        send_error(c, m->request_id, "busy", "helper queue full");
    }
}

typedef struct {
    elms_agent_t  *a;
    elms_client_t *c;
    uint32_t       client_gen;
    uint32_t       req_id;
    char           peer[64];
    char           who[96];
    char           name[33];
    long long      start_ms;
} diag_ctx_t;

static void on_diag_done(int status, const uint8_t *resp, size_t n, void *arg)
{
    diag_ctx_t *ctx = arg;
    elms_agent_t *a = ctx->a;
    a->diag_busy = 0;
    helper_reach_update(a, status);

    long long dur = elms_now_ms() - ctx->start_ms;
    char aud_detail[128];
    snprintf(aud_detail, sizeof(aud_detail), "%s (%lldms)", ctx->name, dur);

    if (status != 0 || resp == NULL || n == 0) {
        const char *code = (status == -2) ? "timeout" : "unavailable";
        if (a->audit != NULL)
            (void)elms_audit_write(a->audit, 1, ctx->peer, ctx->who, "diag_run", aud_detail, code);
        client_auth_t *cur = (ctx->c != NULL) ? elms_client_user(ctx->c) : NULL;
        if (cur != NULL && cur->gen == ctx->client_gen)
            send_error(ctx->c, ctx->req_id, code, status == -2 ? "diagnostic timed out" : "helper unavailable");
        free(ctx);
        return;
    }

    elms_jtok_t tk[32];
    const char *s = (const char *)resp;
    int nt = elms_json_parse(s, n, tk, 32);
    int vok = (nt >= 1) ? elms_json_get(s, tk, 0, "ok") : -1;
    int ok_b = 0;
    if (vok < 0 || elms_json_bool(s, tk, vok, &ok_b) != 0 || !ok_b) {
        char ecode[32] = "failed", emsg[96] = "diagnostic failed";
        int vc = (nt >= 1) ? elms_json_get(s, tk, 0, "code") : -1;
        int vm = (nt >= 1) ? elms_json_get(s, tk, 0, "message") : -1;
        if (vc >= 0) (void)elms_json_str(s, tk, vc, ecode, sizeof(ecode));
        if (vm >= 0) (void)elms_json_str(s, tk, vm, emsg, sizeof(emsg));
        if (a->audit != NULL)
            (void)elms_audit_write(a->audit, 1, ctx->peer, ctx->who, "diag_run", aud_detail, ecode);
        client_auth_t *cur = (ctx->c != NULL) ? elms_client_user(ctx->c) : NULL;
        if (cur != NULL && cur->gen == ctx->client_gen)
            send_error(ctx->c, ctx->req_id, ecode, emsg);
        free(ctx);
        return;
    }

    if (a->audit != NULL)
        (void)elms_audit_write(a->audit, 1, ctx->peer, ctx->who, "diag_run", aud_detail, "ok");

    client_auth_t *cur = (ctx->c != NULL) ? elms_client_user(ctx->c) : NULL;
    if (cur != NULL && cur->gen == ctx->client_gen && n <= sizeof(g_resp)) {
        memcpy(g_resp, resp, n);
        elms_client_send(ctx->c, ctx->req_id, ELMS_MSG_RUN_DIAG, ELMS_FLAG_RESPONSE, g_resp, (uint32_t)n);
    }
    free(ctx);
}

static void h_diag(elms_agent_t *a, elms_client_t *c, const elms_msg_t *m)
{
    char dname[33];
    const char *why = "bad request";
    if (elms_req_diag((const char *)m->payload, m->payload_len, dname, &why) != 0) {
        bad(c, m, why);
        return;
    }

    const elms_diag_entry_t *ent = elms_diag_find(dname);
    if (ent == NULL) {
        send_error(c, m->request_id, "not_found", "unknown diagnostic");
        return;
    }

    client_auth_t *ca = elms_client_user(c);
    char who[96];
    audit_who(who, sizeof(who), ca);

    if (a->cfg.diag_enabled[0] == '\0' || !elms_diag_enabled(a->cfg.diag_enabled, dname)) {
        if (a->audit != NULL)
            (void)elms_audit_write(a->audit, 1, elms_client_peer(c), who, "diag_intent", dname, "disabled");
        send_error(c, m->request_id, "disabled", "diagnostic not enabled");
        return;
    }

    if ((ca ? (int)ca->role : 0) < ent->min_role) {
        deny_role(a, c, m, ca, dname);
        return;
    }

    if (a->diag_busy) {
        send_error(c, m->request_id, "busy", "another diagnostic is already running");
        return;
    }

    if (a->cfg.helper_sock[0] == '\0' || a->hcall == NULL) {
        send_error(c, m->request_id, "unavailable", "helper unavailable");
        return;
    }

    if (a->audit != NULL &&
        elms_audit_write(a->audit, 1, elms_client_peer(c), who, "diag_intent", dname, "pending") != 0) {
        send_error(c, m->request_id, "audit_failed", "audit log write failed; refusing diagnostic");
        return;
    }

    diag_ctx_t *ctx = calloc(1, sizeof(*ctx));
    if (ctx == NULL) {
        send_error(c, m->request_id, "internal", "out of memory");
        return;
    }
    ctx->a = a;
    ctx->c = c;
    ctx->client_gen = ca ? ca->gen : 0;
    ctx->req_id = m->request_id;
    ctx->start_ms = elms_now_ms();
    snprintf(ctx->peer, sizeof(ctx->peer), "%s", elms_client_peer(c));
    snprintf(ctx->who, sizeof(ctx->who), "%s", who);
    snprintf(ctx->name, sizeof(ctx->name), "%s", dname);

    char req[128];
    elms_jw_t w;
    elms_jw_init(&w, req, sizeof(req));
    elms_jw_obj_begin(&w);
    elms_jw_kstr(&w, "op", "diag");
    elms_jw_kstr(&w, "name", dname);
    elms_jw_obj_end(&w);
    int rn = elms_jw_finish(&w);

    a->diag_busy = 1;
    if (rn <= 0 || elms_hcall_submit(a->hcall, req, (size_t)rn, (int)ent->timeout_ms + 2000, on_diag_done, ctx) != 0) {
        a->diag_busy = 0;
        free(ctx);
        send_error(c, m->request_id, "busy", "helper queue full");
    }
}

static void h_logs(elms_agent_t *a, elms_client_t *c, const elms_msg_t *m)
{
    elms_jtok_t tk[REQ_TOKENS];
    const char *s = (const char *)m->payload;
    long long since = 0, limit = 100, since_ts = 0;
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
        if ((v = elms_json_get(s, tk, 0, "since_ts")) >= 0 &&
            (elms_json_int(s, tk, v, &since_ts) != 0 || since_ts < 0)) {
            bad(c, m, "since_ts must be an integer >= 0");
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
    {
        const log_entry_t *le = &a->ring[(id - 1) % LOG_CAP];

        if ((long long)le->ts >= since_ts)
            write_entry(&w, le);
    }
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
        if (a->tokens.n == 0) {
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
    if (a->tokens.n > 0 && (ca == NULL || !ca->authed)) {
        elms_audit_write(a->audit, 1, elms_client_peer(c), "-", "unauthenticated_req", "blocked", "denied");
        send_error(c, m->request_id, "unauthorized", "authenticate first");
        elms_client_close(c);
        return;
    }
    if (!elms_role_can(ca ? ca->role : ELMS_ROLE_NONE, (int)m->type)) {
        deny_role(a, c, m, ca, "request type");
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
    case ELMS_MSG_GET_HISTORY:    h_history(a, c, m);              break;
    case ELMS_MSG_GET_FAULTS:     h_faults(a, c, m);               break;
    case ELMS_MSG_RUN_DIAG:       h_diag(a, c, m);                 break;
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
        ca->authed = (a->tokens.n == 0);
        ca->role = ca->authed ? ELMS_ROLE_ADMIN : ELMS_ROLE_NONE;
        ca->tok_idx = -1;
        ca->gen = ++a->next_client_gen;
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
                         const char *what, const char *fkey)
{
    if (v >= t->warn) {
        if (t->above < 1000000)
            t->above++;
        if (!t->active && t->above >= a->cfg.alert_samples) {
            t->active = 1;
            logf_(a, sev, "sys", 1, "%s %.1f%% is at or above %.0f%%", what, v, t->warn);
            {
                char fd[96];

                snprintf(fd, sizeof(fd), "%.1f%% at or above %.0f%%", v, t->warn);
                f_raise(a, fkey, sev, fd);
            }
        }
    } else if (v < t->warn * HYSTERESIS) {
        t->above = 0;
        if (t->active) {
            t->active = 0;
            logf_(a, "info", "sys", 1, "%s back to normal (%.1f%%)", what, v);
            f_resolve(a, fkey, "back to normal");
        }
    }
}

static void sweep_unauth(elms_client_t *c, void *arg)
{
    elms_agent_t *a = arg;
    client_auth_t *ca = elms_client_user(c);
    if (a->tokens.n > 0 && ca != NULL && !ca->authed &&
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
        if (++a->sample_fail_n == 3)
            f_raise(a, "sample:proc", "error", "cannot read system statistics");
        if (!a->sample_failed) {
            a->sample_failed = 1;
            logf_(a, "error", "sys", 1, "cannot read system statistics");
        }
        return;
    }
    a->sample_failed = 0;
    a->have_snap = 1;
    if (a->sample_fail_n >= 3)
        f_resolve(a, "sample:proc", "statistics readable again");
    a->sample_fail_n = 0;
    hist_push_now(a);

    check_thresh(a, &a->th_cpu, a->snap.cpu_percent, "warning", "cpu", "cpu:");
    check_thresh(a, &a->th_mem, a->snap.mem_percent, "warning", "memory", "mem:");
    for (int i = 0; i < a->cfg.n_mounts; i++) {
        elms_disk_t d;
        char what[80];

        if (elms_sys_disk_usage(a->cfg.mounts[i], &d) != 0)
            continue;
        snprintf(what, sizeof(what), "disk %s", a->cfg.mounts[i]);
        {
            char fk[64];

            snprintf(fk, sizeof(fk), "disk:%.58s", a->cfg.mounts[i]);
            check_thresh(a, &a->th_disk[i], d.used_percent, "critical", what, fk);
        }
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
            if (!net_ignored(e->name)) {
                const char *was = link_state(a->ifs[i].up, a->ifs[i].running);
                char fk[64];

                snprintf(fk, sizeof(fk), "net:%s", e->name);
                if (strcmp(to, "up") == 0)
                    f_resolve(a, fk, "link up");
                else if (strcmp(was, "up") == 0)
                    f_raise(a, fk, "warning", to);
            }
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


/* ---------------- Section 7.6: supervise tick & auto-recovery ---------------- */

static int unit_is_rec(const elms_agent_t *a, const char *u)
{
    for (int i = 0; i < a->cfg.n_rec_units; i++)
        if (strcmp(a->cfg.rec_unit[i], u) == 0)
            return 1;
    return 0;
}

static void on_rec_restart_done(int status, const uint8_t *resp, size_t n, void *arg)
{
    elms_agent_t *a = arg;
    (void)resp; (void)n;
    helper_reach_update(a, status);
}

static void handle_unit_state(elms_agent_t *a, int idx, const char *state, long long now)
{
    const char *unit = a->cfg.svc_name[idx];
    int watched = (a->cfg.svc_allowed[idx] & ELMS_CFG_SVC_WATCH) != 0;
    int is_rec = unit_is_rec(a, unit);
    if (!watched && !is_rec)
        return;

    char fk[80];
    snprintf(fk, sizeof(fk), "svc:%.60s", unit);

    if (strcmp(state, "active") == 0) {
        a->svc_fail_streak[idx] = 0;
        a->rec_due_ms[idx] = 0;
        a->rec_verify_ms[idx] = 0;
        f_resolve(a, fk, "active");
        if (a->rec != NULL && is_rec)
            elms_rec_on_healthy(a->rec, unit, now);
        return;
    }

    if (a->svc_fail_streak[idx] < 255)
        a->svc_fail_streak[idx]++;

    if (a->svc_fail_streak[idx] < 2 && a->rec_verify_ms[idx] == 0)
        return;

    char det[96];
    snprintf(det, sizeof(det), "state %s", state);
    f_raise(a, fk, "error", det);

    if (a->rec != NULL && is_rec && a->rec_due_ms[idx] == 0 && a->rec_verify_ms[idx] == 0) {
        elms_rec_decision_t dec = elms_rec_on_failure(a->rec, unit, now);
        if (dec.action == ELMS_REC_RESTART_AT) {
            a->rec_due_ms[idx] = dec.at_ms;
            long long in_ms = dec.at_ms - now;
            if (in_ms < 0) in_ms = 0;
            snprintf(det, sizeof(det), "%s, restart %d of %d at +%llds",
                     state, dec.attempt, a->cfg.rec_max_restarts, (in_ms + 500) / 1000);
            (void)elms_fault_raise(a->faults, fk, ELMS_SEV_ERROR, det, now_s());
        } else if (dec.action == ELMS_REC_GIVE_UP) {
            (void)elms_fault_raise(a->faults, fk, ELMS_SEV_CRITICAL, "auto-recovery gave up", now_s());
            (void)elms_fault_failed(a->faults, fk, "max_restarts reached", now_s());
        }
    }
}

static void on_status_poll_done(int status, const uint8_t *resp, size_t n, void *arg)
{
    elms_agent_t *a = arg;
    a->status_inflight = 0;
    helper_reach_update(a, status);
    long long now = elms_now_ms();

    if (status != 0 || resp == NULL || n == 0) {
        if (status == -2)
            a->status_timeouts++;
        if (a->status_timeouts >= 2) {
            for (int i = 0; i < a->cfg.n_services; i++)
                handle_unit_state(a, i, "unknown", now);
        }
        return;
    }
    a->status_timeouts = 0;

    elms_jtok_t tk[32];
    const char *s = (const char *)resp;
    int nt = elms_json_parse(s, n, tk, 32);
    int vs = (nt >= 1) ? elms_json_get(s, tk, 0, "states") : -1;
    if (vs < 0 || tk[vs].type != ELMS_JT_OBJ)
        return;

    for (int i = 0; i < a->cfg.n_services; i++) {
        int vu = elms_json_get(s, tk, vs, a->cfg.svc_name[i]);
        char st[32];
        if (vu >= 0 && elms_json_str(s, tk, vu, st, sizeof(st)) == 0)
            handle_unit_state(a, i, st, now);
    }
}

static void submit_status_poll(elms_agent_t *a)
{
    if (a->hcall == NULL || a->status_inflight)
        return;

    char req[512];
    elms_jw_t w;
    elms_jw_init(&w, req, sizeof(req));
    elms_jw_obj_begin(&w);
    elms_jw_kstr(&w, "op", "status");
    elms_jw_key(&w, "units");
    elms_jw_arr_begin(&w);
    int cnt = 0;
    for (int i = 0; i < a->cfg.n_services; i++) {
        if ((a->cfg.svc_allowed[i] & ELMS_CFG_SVC_WATCH) || unit_is_rec(a, a->cfg.svc_name[i])) {
            elms_jw_str(&w, a->cfg.svc_name[i]);
            cnt++;
        }
    }
    elms_jw_arr_end(&w);
    elms_jw_obj_end(&w);
    int rn = elms_jw_finish(&w);

    if (cnt > 0 && rn > 0 && elms_hcall_submit(a->hcall, req, (size_t)rn, 2500, on_status_poll_done, a) == 0)
        a->status_inflight = 1;
}

static void on_supervise(int fd, uint32_t ev, void *arg)
{
    elms_agent_t *a = arg;
    uint64_t exp;
    (void)ev;
    (void)read(fd, &exp, sizeof(exp));

    long long now = elms_now_ms();
    int need_verify = 0;

    for (int i = 0; i < a->cfg.n_services; i++) {
        if (a->rec_verify_ms[i] != 0 && now >= a->rec_verify_ms[i]) {
            a->rec_verify_ms[i] = 0;
            need_verify = 1;
        }
        if (a->rec_due_ms[i] != 0 && now >= a->rec_due_ms[i]) {
            const char *unit = a->cfg.svc_name[i];
            char fk[80], detail[96], req[256];
            a->rec_due_ms[i] = 0;

            snprintf(fk, sizeof(fk), "svc:%.60s", unit);
            snprintf(detail, sizeof(detail), "restart %s", unit);

            if (a->audit != NULL &&
                elms_audit_write(a->audit, 1, "local", "recovery", "service_intent", detail, "pending") != 0)
                continue;

            elms_jw_t w;
            elms_jw_init(&w, req, sizeof(req));
            elms_jw_obj_begin(&w);
            elms_jw_kstr(&w, "op", "service");
            elms_jw_kstr(&w, "service", unit);
            elms_jw_kstr(&w, "action", "restart");
            elms_jw_obj_end(&w);
            int rn = elms_jw_finish(&w);

            if (rn > 0 && a->hcall != NULL &&
                elms_hcall_submit(a->hcall, req, (size_t)rn, 17000, on_rec_restart_done, a) == 0) {
                (void)elms_fault_recovering(a->faults, fk, "restart submitted", now_s());
                if (a->rec != NULL)
                    elms_rec_on_attempt(a->rec, unit, now);
                a->rec_verify_ms[i] = now + 3000;
                if (a->audit != NULL)
                    (void)elms_audit_write(a->audit, 1, "local", "recovery", "recovery_restart", detail, "submitted");
            }
        }
    }

    if (--a->svc_poll_cd <= 0 || need_verify) {
        a->svc_poll_cd = a->cfg.svc_poll_s > 0 ? a->cfg.svc_poll_s : 10;
        submit_status_poll(a);
    }
}

/* ---------------- Section 7.7/7.8: cert expiry, reload, watchdog ---------------- */

static void check_cert_expiry(elms_agent_t *a)
{
    if (!a->cfg.tls_enabled || a->cfg.tls_cert_file[0] == '\0') {
        a->cert_days = -1;
        return;
    }
    int days = elms_tls_cert_days_left(a->cfg.tls_cert_file, time(NULL));
    a->cert_days = days;
    if (days < 0)
        return;
    if (days < 7) {
        char det[96];
        snprintf(det, sizeof(det), "agent certificate expires in %d day(s)", days);
        f_raise(a, "cert:agent", "critical", det);
    } else if (days < 30) {
        char det[96];
        snprintf(det, sizeof(det), "agent certificate expires in %d day(s)", days);
        f_raise(a, "cert:agent", "warning", det);
    } else {
        f_resolve(a, "cert:agent", "agent certificate valid");
    }
}

typedef struct {
    elms_agent_t *a;
    int           map[ELMS_TOKENS_MAX];
    int           revoked;
} reconcile_ctx_t;

static void on_reconcile_client(elms_client_t *c, void *arg)
{
    reconcile_ctx_t *rc = arg;
    client_auth_t *ca = elms_client_user(c);
    if (ca == NULL)
        return;

    if (rc->a->tokens.n == 0) {
        ca->authed = 1;
        ca->role = ELMS_ROLE_ADMIN;
        ca->tok_idx = -1;
        return;
    }
    if (!ca->authed)
        return;
    if (ca->tok_idx < 0 || ca->tok_idx >= ELMS_TOKENS_MAX || rc->map[ca->tok_idx] < 0) {
        rc->revoked++;
        elms_client_close(c);
        return;
    }
    int ni = rc->map[ca->tok_idx];
    ca->tok_idx = ni;
    ca->role = rc->a->tokens.e[ni].role;
    snprintf(ca->token_name, sizeof(ca->token_name), "%s", rc->a->tokens.e[ni].name);
}

int elms_agent_reload(elms_agent_t *a, const char *cfg_path)
{
    if (a == NULL || cfg_path == NULL || cfg_path[0] == '\0')
        return -1;

    elms_config_t nc;
    char err[200];
    if (elms_config_load(cfg_path, &nc, err, sizeof(err)) != 0) {
        logf_(a, "error", "agent", 1, "config reload failed: %s", err);
        if (a->audit != NULL)
            (void)elms_audit_write(a->audit, 1, "local", "sighup", "config_reload_failed", err, "failed");
        f_raise(a, "config:reload", "warning", err);
        return -1;
    }

    elms_tokens_t ntok;
    memset(&ntok, 0, sizeof(ntok));
    if (nc.token_file[0] != '\0') {
        char terr[160];
        if (elms_tokens_load(nc.token_file, &ntok, terr, sizeof(terr)) != 0) {
            logf_(a, "error", "agent", 1, "config reload failed: %s", terr);
            if (a->audit != NULL)
                (void)elms_audit_write(a->audit, 1, "local", "sighup", "config_reload_failed", terr, "failed");
            f_raise(a, "config:reload", "warning", terr);
            return -1;
        }
    } else if (nc.auth_token[0] != '\0') {
        char lc[65];
        memset(lc, 0, sizeof(lc));
        for (int k = 0; k < 64 && nc.auth_token[k] != '\0'; k++)
            lc[k] = (char)tolower((unsigned char)nc.auth_token[k]);
        if (elms_tokens_legacy(lc, &ntok) != 0) {
            explicit_bzero(lc, sizeof(lc));
            f_raise(a, "config:reload", "warning", "invalid legacy auth_token");
            return -1;
        }
        explicit_bzero(lc, sizeof(lc));
    }

    if (strcmp(a->cfg.bind_ip, nc.bind_ip) != 0)
        logf_(a, "warning", "agent", 0, "restart required for bind");
    if (a->cfg.port != nc.port)
        logf_(a, "warning", "agent", 0, "restart required for listen_port");
    if (strcmp(a->cfg.device_id, nc.device_id) != 0)
        logf_(a, "warning", "agent", 0, "restart required for device_id");
    if (a->cfg.sample_ms != nc.sample_ms)
        logf_(a, "warning", "agent", 0, "restart required for sample_interval_ms");
    if (a->cfg.hist_samples != nc.hist_samples)
        logf_(a, "warning", "agent", 0, "restart required for history samples");
    if (strcmp(a->cfg.faults_state_file, nc.faults_state_file) != 0)
        logf_(a, "warning", "agent", 0, "restart required for faults state_file");

    char changed[256] = "";
    size_t co = 0;
#define ADD_CHG(k) do { \
    size_t kl = strlen(k); \
    if (co + kl + 2 < sizeof(changed)) { \
        if (co > 0) changed[co++] = ','; \
        memcpy(changed + co, k, kl); co += kl; changed[co] = '\0'; \
    } \
} while (0)

    if (a->cfg.cpu_warn != nc.cpu_warn) ADD_CHG("cpu_warn");
    if (a->cfg.mem_warn != nc.mem_warn) ADD_CHG("mem_warn");
    if (a->cfg.disk_crit != nc.disk_crit) ADD_CHG("disk_crit");
    if (a->cfg.allow_service_actions != nc.allow_service_actions) ADD_CHG("allow_service_actions");
    if (a->cfg.svc_poll_s != nc.svc_poll_s) ADD_CHG("svc_poll_s");
    if (a->cfg.faults_max_kb != nc.faults_max_kb) ADD_CHG("faults_max_kb");
    if (strcmp(a->cfg.token_file, nc.token_file) != 0) ADD_CHG("token_file");
    if (strcmp(a->cfg.diag_enabled, nc.diag_enabled) != 0) ADD_CHG("diag_enabled");
    if (a->cfg.n_services != nc.n_services) ADD_CHG("services");
    if (a->cfg.n_rec_units != nc.n_rec_units) ADD_CHG("recovery");
#undef ADD_CHG

    reconcile_ctx_t rctx;
    rctx.a = a;
    rctx.revoked = 0;
    elms_tokens_reconcile(&a->tokens, &ntok, rctx.map);

    explicit_bzero(&a->tokens, sizeof(a->tokens));
    a->tokens = ntok;
    a->cfg = nc;

    if (a->srv != NULL)
        elms_server_for_each_client(a->srv, on_reconcile_client, &rctx);

    for (int i = 0; i < a->cfg.n_services; i++) {
        unsigned b = a->cfg.svc_allowed[i], bits = 0;
        if (b & ELMS_CFG_SVC_START)   bits |= ELMS_SVC_ALLOW_START;
        if (b & ELMS_CFG_SVC_STOP)    bits |= ELMS_SVC_ALLOW_STOP;
        if (b & ELMS_CFG_SVC_RESTART) bits |= ELMS_SVC_ALLOW_RESTART;
        a->rules[i].name = a->cfg.svc_name[i];
        a->rules[i].allowed = bits;
    }
    (void)elms_svc_init(a->rules, (size_t)a->cfg.n_services);

    elms_rec_destroy(a->rec);
    a->rec = NULL;
    if (a->cfg.n_rec_units > 0) {
        elms_rec_cfg_t rcfg = {
            .max_restarts = a->cfg.rec_max_restarts,
            .window_s = (uint32_t)a->cfg.rec_window_s,
            .backoff_ms = (uint32_t)a->cfg.rec_backoff_ms,
            .backoff_max_ms = (uint32_t)a->cfg.rec_backoff_max_ms,
            .stable_s = (uint32_t)a->cfg.rec_stable_s
        };
        const char *uptr[ELMS_CFG_MAX_REC];
        for (int i = 0; i < a->cfg.n_rec_units; i++)
            uptr[i] = a->cfg.rec_unit[i];
        a->rec = elms_rec_create(&rcfg, uptr, a->cfg.n_rec_units);
    }

    a->th_cpu.warn = a->cfg.cpu_warn;
    a->th_mem.warn = a->cfg.mem_warn;
    for (int i = 0; i < a->cfg.n_mounts; i++)
        a->th_disk[i].warn = a->cfg.disk_crit;

    check_cert_expiry(a);
    f_resolve(a, "config:reload", "configuration reloaded");

    const char *det = changed[0] ? changed : "no_changes";
    logf_(a, "info", "agent", 1, "config reloaded (%s), revoked %d session(s)", det, rctx.revoked);
    if (a->audit != NULL)
        (void)elms_audit_write(a->audit, 1, "local", "sighup", "config_reload", det, "ok");
    return 0;
}

static void on_watchdog(int fd, uint32_t ev, void *arg)
{
    elms_agent_t *a = arg;
    uint64_t exp;
    (void)ev;
    (void)read(fd, &exp, sizeof(exp));

    (void)elms_notify("WATCHDOG=1");
    if (--a->wd_status_cd <= 0) {
        char st[160];
        int act = elms_faults_active(a->faults, NULL);
        snprintf(st, sizeof(st), "STATUS=clients=%d faults=%d",
                 a->srv ? elms_server_client_count(a->srv) : 0, act);
        (void)elms_notify(st);
        a->wd_status_cd = 6;
    }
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
    a->tfd = a->nlfd = a->sup_tfd = a->wd_tfd = -1;
    a->cert_days = -1;
    a->start_ms = elms_now_ms();

    if (elms_sys_init() != 0)
        goto fail;

    if (a->cfg.token_file[0] != '\0') {
        char terr[160];

        if (elms_tokens_load(a->cfg.token_file, &a->tokens, terr, sizeof(terr)) != 0) {
            logf_(a, "error", "agent", 0, "%s", terr);
            goto fail;
        }
    } else if (a->cfg.auth_token[0] != '\0') {
        char lc[65];

        memset(lc, 0, sizeof(lc));
        for (int k = 0; k < 64 && a->cfg.auth_token[k] != '\0'; k++)
            lc[k] = (char)tolower((unsigned char)a->cfg.auth_token[k]);
        if (elms_tokens_legacy(lc, &a->tokens) != 0) {
            logf_(a, "error", "agent", 0, "auth_token must be 64 hex characters");
            goto fail;
        }
        explicit_bzero(lc, sizeof(lc));
        logf_(a, "warning", "agent", 0, "using the legacy auth_token as role admin; migrate to token_file");
    }
    a->hist = elms_hist_create(a->cfg.hist_samples >= 600 ? (size_t)a->cfg.hist_samples : 3600);
    if (a->hist == NULL)
        goto fail;
    a->faults = elms_faults_create(a->cfg.faults_state_file[0] ? a->cfg.faults_state_file : NULL,
                                   (uint32_t)a->cfg.faults_max_kb, fault_hook, a);
    if (a->faults == NULL)
        goto fail;
    {
        int skipped = elms_faults_load(a->faults, now_s());

        if (skipped > 0)
            logf_(a, "warning", "fault", 0, "skipped %d bad line(s) in the fault history", skipped);
    }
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

    if (a->cfg.helper_sock[0] != '\0') {
        a->hcall = elms_hcall_create(loop, a->cfg.helper_sock);
        if (a->hcall == NULL)
            goto fail;
    }
    if (a->cfg.n_rec_units > 0) {
        elms_rec_cfg_t rcfg = {
            .max_restarts = a->cfg.rec_max_restarts,
            .window_s = (uint32_t)a->cfg.rec_window_s,
            .backoff_ms = (uint32_t)a->cfg.rec_backoff_ms,
            .backoff_max_ms = (uint32_t)a->cfg.rec_backoff_max_ms,
            .stable_s = (uint32_t)a->cfg.rec_stable_s
        };
        const char *uptr[ELMS_CFG_MAX_REC];
        for (int i = 0; i < a->cfg.n_rec_units; i++)
            uptr[i] = a->cfg.rec_unit[i];
        a->rec = elms_rec_create(&rcfg, uptr, a->cfg.n_rec_units);
        if (a->rec == NULL)
            goto fail;
    }

    a->sup_tfd = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
    if (a->sup_tfd < 0)
        goto fail;
    {
        struct itimerspec sits;
        memset(&sits, 0, sizeof(sits));
        sits.it_interval.tv_sec = 1;
        sits.it_value.tv_sec = 1;
        if (timerfd_settime(a->sup_tfd, 0, &sits, NULL) != 0)
            goto fail;
    }
    a->svc_poll_cd = 1;
    a->sup_tw = elms_loop_add(loop, a->sup_tfd, EPOLLIN, on_supervise, a);
    if (a->sup_tw == NULL)
        goto fail;

    check_cert_expiry(a);

    int wd_ms = elms_watchdog_interval_ms();
    if (wd_ms > 0) {
        a->wd_tfd = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
        if (a->wd_tfd < 0)
            goto fail;
        struct itimerspec wits;
        memset(&wits, 0, sizeof(wits));
        wits.it_interval.tv_sec  = wd_ms / 1000;
        wits.it_interval.tv_nsec = (long)(wd_ms % 1000) * 1000000L;
        wits.it_value = wits.it_interval;
        if (timerfd_settime(a->wd_tfd, 0, &wits, NULL) != 0)
            goto fail;
        a->wd_status_cd = 1;
        a->wd_tw = elms_loop_add(loop, a->wd_tfd, EPOLLIN, on_watchdog, a);
        if (a->wd_tw == NULL)
            goto fail;
    }

    (void)elms_notify("READY=1");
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
    (void)elms_notify("STOPPING=1");
    if (a->wd_tw != NULL)
        elms_loop_del(a->loop, a->wd_tw);
    if (a->wd_tfd >= 0)
        close(a->wd_tfd);
    if (a->sup_tw != NULL)
        elms_loop_del(a->loop, a->sup_tw);
    if (a->sup_tfd >= 0)
        close(a->sup_tfd);
    if (a->tw != NULL)
        elms_loop_del(a->loop, a->tw);
    if (a->tfd >= 0)
        close(a->tfd);
    if (a->nw != NULL)
        elms_loop_del(a->loop, a->nw);
    if (a->nlfd >= 0)
        close(a->nlfd);
    elms_hcall_destroy(a->hcall);
    elms_rec_destroy(a->rec);
    elms_faults_destroy(a->faults);
    elms_hist_destroy(a->hist);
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
