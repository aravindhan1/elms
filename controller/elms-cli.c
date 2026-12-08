#define _GNU_SOURCE

#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "elms_diag.h"
#include "elms_duration.h"
#include "elms_json.h"
#include "elms_link.h"
#include "fleetconf.h"

#define RESP_MAX 262144
#define TOK_MAX  40000
#define RS       ((const char *)g_resp)

enum {
    RC_OK          = 0,
    RC_USAGE       = 1,
    RC_CONNECT     = 2,
    RC_REQUEST     = 3,
    RC_REMOTE      = 4,
    RC_BADREPLY    = 5,
    RC_TLS         = 6,
    RC_AUTH        = 7,
    RC_FORBIDDEN   = 8,
    RC_UNSUPPORTED = 9,
    RC_PARTIAL     = 10,
    RC_CONFIG      = 11
};

static elms_link_t *g_link;
static int g_raw;
static int g_tls_on;
static uint8_t g_resp[RESP_MAX + 1];
static elms_jtok_t g_tok[TOK_MAX];
static char g_caps[256];
static int g_caps_checked;

/* ---------- reading fields of the last reply (g_resp / g_tok) ---------- */

static double jd(int obj, const char *k, double dflt)
{
    double d;
    int v = elms_json_get(RS, g_tok, obj, k);
    return (v >= 0 && elms_json_dbl(RS, g_tok, v, &d) == 0) ? d : dflt;
}

static long long ji(int obj, const char *k, long long dflt)
{
    long long x;
    int v = elms_json_get(RS, g_tok, obj, k);
    return (v >= 0 && elms_json_int(RS, g_tok, v, &x) == 0) ? x : dflt;
}

static int jb(int obj, const char *k)
{
    int b = 0, v = elms_json_get(RS, g_tok, obj, k);
    return (v >= 0 && elms_json_bool(RS, g_tok, v, &b) == 0) ? b : 0;
}

static void js(int obj, const char *k, char *out, size_t cap)
{
    int v = elms_json_get(RS, g_tok, obj, k);
    if (v < 0 || elms_json_str(RS, g_tok, v, out, cap) != 0)
        snprintf(out, cap, "?");
}

static int jarr(int obj, const char *k)
{
    int v = elms_json_get(RS, g_tok, obj, k);
    return (v >= 0 && g_tok[v].type == ELMS_JT_ARR) ? v : -1;
}

/* ---------- connection and requests ---------- */

static int ensure_connected(int total_ms)
{
    long long end = elms_now_ms() + total_ms;

    for (;;) {
        int retry = 0;
        int rc = elms_link_ensure(g_link, &retry);
        if (rc == ELMS_LINK_OK)
            return RC_OK;
        if (rc == ELMS_LINK_REMOTE)
            return RC_AUTH;
        if (rc == ELMS_LINK_PROTOCOL && g_tls_on)
            return RC_TLS;
        if (elms_now_ms() + retry > end)
            return g_tls_on ? RC_TLS : RC_CONNECT;
        usleep((useconds_t)retry * 1000);
    }
}

static int classify_remote_code(const char *code)
{
    if (strcmp(code, "unauthorized") == 0 || strcmp(code, "auth_failed") == 0)
        return RC_AUTH;
    if (strcmp(code, "forbidden") == 0 || strcmp(code, "denied") == 0)
        return RC_FORBIDDEN;
    if (strcmp(code, "unsupported") == 0 || strcmp(code, "unknown_type") == 0)
        return RC_UNSUPPORTED;
    return RC_REMOTE;
}

static int print_remote(uint32_t n)
{
    char code[32], msg[160];

    g_resp[n] = '\0';
    int cnt = elms_json_parse(RS, n, g_tok, TOK_MAX);
    if (cnt >= 1 && g_tok[0].type == ELMS_JT_OBJ) {
        js(0, "code", code, sizeof(code));
        js(0, "message", msg, sizeof(msg));
    } else {
        snprintf(code, sizeof(code), "error");
        msg[0] = '\0';
    }
    fprintf(stderr, "the agent refused: %s%s%s\n", code, msg[0] ? ": " : "", msg);
    return classify_remote_code(code);
}

static int ask_internal(uint8_t type, const char *req, int *ntok, int honor_raw)
{
    uint32_t n = 0;

    *ntok = 0;
    if (!elms_link_connected(g_link)) {
        int crc = ensure_connected(5000);
        if (crc != RC_OK) {
            if (crc == RC_AUTH)
                fprintf(stderr, "authentication failed\n");
            else if (crc == RC_TLS)
                fprintf(stderr, "TLS handshake or certificate verification failed\n");
            else
                fprintf(stderr, "cannot connect to the agent\n");
            return crc;
        }
    }
    int rc = elms_link_request(g_link, type, req, req ? (uint32_t)strlen(req) : 0,
                               g_resp, RESP_MAX, &n);
    if (rc == ELMS_LINK_REMOTE)
        return print_remote(n);
    if (rc != ELMS_LINK_OK) {
        fprintf(stderr, "request failed: %s\n", elms_link_strerror(rc));
        return RC_REQUEST;
    }
    g_resp[n] = '\0';
    if (honor_raw && g_raw) {
        fwrite(g_resp, 1, n, stdout);
        putchar('\n');
        return 0;
    }
    *ntok = elms_json_parse(RS, n, g_tok, TOK_MAX);
    if (*ntok < 1 || g_tok[0].type != ELMS_JT_OBJ) {
        fprintf(stderr, "bad reply from the agent\n");
        return RC_BADREPLY;
    }
    return 0;
}

static int ask(uint8_t type, const char *req, int *ntok)
{
    return ask_internal(type, req, ntok, 1);
}

static int probe_caps(void)
{
    if (g_caps_checked)
        return 0;
    int n = 0;
    int rc = ask_internal(ELMS_MSG_HELLO, "{\"client\":\"elms-cli\",\"proto\":1}", &n, 0);
    if (rc != 0)
        return rc;
    g_caps[0] = '\0';
    int a = jarr(0, "caps");
    size_t off = 0;
    for (int i = 0, e = a + 1; a >= 0 && i < g_tok[a].size; i++, e = g_tok[e].next) {
        char cap[32];
        if (elms_json_str(RS, g_tok, e, cap, sizeof(cap)) == 0) {
            size_t l = strlen(cap);
            if (off + l + 3 < sizeof(g_caps)) {
                g_caps[off++] = ',';
                memcpy(g_caps + off, cap, l);
                off += l;
                g_caps[off] = ',';
                g_caps[off + 1] = '\0';
            }
        }
    }
    g_caps_checked = 1;
    return 0;
}

static int has_cap(const char *cap)
{
    char needle[40];
    snprintf(needle, sizeof(needle), ",%s,", cap);
    return strstr(g_caps, needle) != NULL;
}

static void fmt_uptime(long long s, char *out, size_t cap)
{
    long long d = s / 86400, h = (s % 86400) / 3600, m = (s % 3600) / 60;

    if (d > 0)
        snprintf(out, cap, "%lldd %lldh %lldm", d, h, m);
    else
        snprintf(out, cap, "%lldh %lldm", h, m);
}

static void fmt_age(long long sec, char *out, size_t cap)
{
    if (sec < 0) sec = 0;
    if (sec < 60)
        snprintf(out, cap, "%llds", sec);
    else if (sec < 3600)
        snprintf(out, cap, "%lldm", sec / 60);
    else if (sec < 86400)
        snprintf(out, cap, "%lldh", sec / 3600);
    else
        snprintf(out, cap, "%lldd", sec / 86400);
}

static void fmt_time(long long ts, char *out, size_t cap)
{
    time_t t = (time_t)ts;
    struct tm tm;

    if (localtime_r(&t, &tm) == NULL || strftime(out, cap, "%Y-%m-%d %H:%M:%S", &tm) == 0)
        snprintf(out, cap, "%lld", ts);
}

/* ---------- commands ---------- */

static int cmd_info(void)
{
    char dev[40], ver[24], role[24], up[40];
    int n, rc = ask(ELMS_MSG_HELLO, "{\"client\":\"elms-cli\",\"proto\":1}", &n);

    if (rc != 0 || g_raw)
        return rc;
    js(0, "device_id", dev, sizeof(dev));
    js(0, "agent", ver, sizeof(ver));
    js(0, "role", role, sizeof(role));
    fmt_uptime(ji(0, "uptime_s", 0), up, sizeof(up));
    long long cdays = ji(0, "cert_days_left", -1);
    long long faults = ji(0, "faults_active", 0);

    printf("Device ID:     %s\n", dev);
    printf("Agent:         %s\n", ver);
    printf("Role:          %s\n", role);
    if (cdays >= 0)
        printf("Cert expiry:   %lld days left\n", cdays);
    printf("Active faults: %lld\n", faults);
    printf("Agent up:      %s\n", up);
    printf("Status:        ONLINE\n");
    return 0;
}

static int cmd_sysinfo(void)
{
    char up[40];
    int n, rc = ask(ELMS_MSG_GET_SYSINFO, NULL, &n);

    if (rc != 0 || g_raw)
        return rc;
    printf("CPU Usage:       %.1f%%\n", jd(0, "cpu_percent", 0));
    printf("RAM Usage:       %.1f%%\n", jd(0, "mem_percent", 0));

    int t = elms_json_get(RS, g_tok, 0, "temp_c");
    if (t >= 0 && g_tok[t].type == ELMS_JT_NUM)
        printf("Temperature:     %.1f C\n", jd(0, "temp_c", 0));
    else
        printf("Temperature:     unsupported\n");

    int l = jarr(0, "load");
    if (l >= 0 && g_tok[l].size == 3) {
        double v[3];
        int j = l + 1;
        for (int i = 0; i < 3; i++, j = g_tok[j].next)
            if (elms_json_dbl(RS, g_tok, j, &v[i]) != 0)
                v[i] = 0;
        printf("Load average:    %.2f %.2f %.2f\n", v[0], v[1], v[2]);
    }
    fmt_uptime(ji(0, "uptime_s", 0), up, sizeof(up));
    printf("System Uptime:   %s\n", up);

    int d = jarr(0, "disk");
    for (int i = 0, e = d + 1; d >= 0 && i < g_tok[d].size; i++, e = g_tok[e].next) {
        char mnt[64];
        js(e, "mount", mnt, sizeof(mnt));
        printf("Storage %-8s %.1f%%  (%.1f of %.1f GB)\n", mnt, jd(e, "used_percent", 0),
               (double)ji(e, "used_bytes", 0) / 1073741824.0,
               (double)ji(e, "total_bytes", 0) / 1073741824.0);
    }
    return 0;
}

static int cmd_network(void)
{
    int n, rc = ask(ELMS_MSG_GET_NETWORK, NULL, &n);
    int a;

    if (rc != 0 || g_raw)
        return rc;
    printf("%-12s %-17s %-16s %-8s %10s %10s\n", "NAME", "MAC", "IPV4", "LINK", "RX(MB)", "TX(MB)");
    a = jarr(0, "interfaces");
    for (int i = 0, e = a + 1; a >= 0 && i < g_tok[a].size; i++, e = g_tok[e].next) {
        char name[24], mac[24], ip[24];
        const char *link = !jb(e, "up") ? "down" : (jb(e, "running") ? "up" : "no-link");

        js(e, "name", name, sizeof(name));
        js(e, "mac", mac, sizeof(mac));
        js(e, "ipv4", ip, sizeof(ip));
        printf("%-12s %-17s %-16s %-8s %10.2f %10.2f\n", name, mac, ip, link,
               (double)ji(e, "rx_bytes", 0) / 1048576.0, (double)ji(e, "tx_bytes", 0) / 1048576.0);
    }
    return 0;
}

static int cmd_processes(int argc, char **argv)
{
    const char *filter = NULL, *sort = "pid";
    long limit = 200;
    char req[256];
    elms_jw_t w;
    int n, rc, a;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--sort") == 0 && i + 1 < argc)        sort = argv[++i];
        else if (strcmp(argv[i], "--limit") == 0 && i + 1 < argc)  limit = atol(argv[++i]);
        else if (argv[i][0] != '-' && filter == NULL)              filter = argv[i];
        else {
            fprintf(stderr, "usage: processes [filter] [--sort pid|rss|cpu] [--limit N]\n");
            return RC_USAGE;
        }
    }
    elms_jw_init(&w, req, sizeof(req));
    elms_jw_obj_begin(&w);
    if (filter != NULL)
        elms_jw_kstr(&w, "filter", filter);
    elms_jw_kint(&w, "limit", limit);
    elms_jw_kstr(&w, "sort", sort);
    elms_jw_obj_end(&w);
    if (elms_jw_finish(&w) < 0) {
        fprintf(stderr, "argument too long\n");
        return RC_USAGE;
    }

    rc = ask(ELMS_MSG_GET_PROCESSES, req, &n);
    if (rc != 0 || g_raw)
        return rc;
    printf("%7s %7s %s %-24s %10s %9s\n", "PID", "PPID", "S", "NAME", "RSS(KB)", "CPU(s)");
    a = jarr(0, "processes");
    for (int i = 0, e = a + 1; a >= 0 && i < g_tok[a].size; i++, e = g_tok[e].next) {
        char name[40], st[4];
        js(e, "name", name, sizeof(name));
        js(e, "state", st, sizeof(st));
        printf("%7lld %7lld %s %-24.24s %10lld %9.2f\n", ji(e, "pid", 0), ji(e, "ppid", 0), st, name,
               ji(e, "rss_kb", 0), jd(e, "cpu_s", 0));
    }
    printf("\n%lld of %lld processes shown%s\n", ji(0, "count", 0), ji(0, "total", 0),
           jb(0, "truncated") ? " (truncated)" : "");
    return 0;
}

static int cmd_services(void)
{
    int n, rc = ask(ELMS_MSG_GET_SERVICES, NULL, &n);
    int a;

    if (rc != 0 || g_raw)
        return rc;
    printf("%-34s %-12s %s\n", "SERVICE", "STATE", "ALLOWED ACTIONS");
    a = jarr(0, "services");
    for (int i = 0, e = a + 1; a >= 0 && i < g_tok[a].size; i++, e = g_tok[e].next) {
        char name[64], state[24], acts[40] = "";

        js(e, "name", name, sizeof(name));
        js(e, "state", state, sizeof(state));
        if (jb(e, "can_start"))   strcat(acts, "start ");
        if (jb(e, "can_stop"))    strcat(acts, "stop ");
        if (jb(e, "can_restart")) strcat(acts, "restart");
        printf("%-34s %-12s %s\n", name, state, acts[0] ? acts : "-");
    }
    if (!jb(0, "actions_enabled"))
        printf("\n(service actions are disabled on this agent)\n");
    return 0;
}

static int cmd_service(int argc, char **argv)
{
    char req[256], svc[64], act[16], state[24];
    elms_jw_t w;
    int n, rc;

    if (argc != 3) {
        fprintf(stderr, "usage: service <start|stop|restart> <name.service>\n");
        return RC_USAGE;
    }
    elms_jw_init(&w, req, sizeof(req));
    elms_jw_obj_begin(&w);
    elms_jw_kstr(&w, "service", argv[2]);
    elms_jw_kstr(&w, "action", argv[1]);
    elms_jw_obj_end(&w);
    if (elms_jw_finish(&w) < 0) {
        fprintf(stderr, "argument too long\n");
        return RC_USAGE;
    }
    rc = ask(ELMS_MSG_SERVICE_ACTION, req, &n);
    if (rc != 0 || g_raw)
        return rc;
    js(0, "service", svc, sizeof(svc));
    js(0, "action", act, sizeof(act));
    js(0, "state", state, sizeof(state));
    printf("%s: %s -> now %s\n", svc, act, state);
    return 0;
}

static int sev_rank(const char *s)
{
    return strcmp(s, "critical") == 0 ? 3 : strcmp(s, "error") == 0 ? 2 :
           strcmp(s, "warning") == 0 ? 1 : 0;
}

static int cmd_logs(int argc, char **argv)
{
    int minrank = 0, n, rc, a;
    long limit = 256;
    long long since_ts = 0;
    char req[128];

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--severity") == 0 && i + 1 < argc)    minrank = sev_rank(argv[++i]);
        else if (strcmp(argv[i], "--limit") == 0 && i + 1 < argc)  limit = atol(argv[++i]);
        else if (strcmp(argv[i], "--since") == 0 && i + 1 < argc) {
            long long dur = 0;
            if (elms_parse_duration(argv[++i], &dur) != 0) {
                fprintf(stderr, "invalid --since duration (use e.g. 90s, 15m, 1h, 2d)\n");
                return RC_USAGE;
            }
            since_ts = (long long)time(NULL) - dur;
            if (since_ts < 0) since_ts = 0;
        } else {
            fprintf(stderr, "usage: logs [--severity info|warning|error|critical] [--limit N] [--since DUR]\n");
            return RC_USAGE;
        }
    }
    if (since_ts > 0)
        snprintf(req, sizeof(req), "{\"limit\":%ld,\"since_ts\":%lld}", limit, since_ts);
    else
        snprintf(req, sizeof(req), "{\"limit\":%ld}", limit);

    rc = ask(ELMS_MSG_GET_LOGS, req, &n);
    if (rc != 0 || g_raw)
        return rc;
    a = jarr(0, "entries");
    for (int i = 0, e = a + 1; a >= 0 && i < g_tok[a].size; i++, e = g_tok[e].next) {
        char sev[16], src[16], msg[160], when[32];
        long long ets = ji(e, "ts", 0);

        if (since_ts > 0 && ets < since_ts)
            continue;
        js(e, "severity", sev, sizeof(sev));
        if (sev_rank(sev) < minrank)
            continue;
        js(e, "source", src, sizeof(src));
        js(e, "msg", msg, sizeof(msg));
        fmt_time(ets, when, sizeof(when));
        printf("%s  #%-5lld %-8s %-5s %s\n", when, ji(e, "id", 0), sev, src, msg);
    }
    return 0;
}

static int cmd_history(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: history <cpu|mem|temp|load|disk|rx|tx> --last <dur> [--points N]\n");
        return RC_USAGE;
    }
    const char *metric = argv[1];
    long long last_s = 3600;
    long points = 60;

    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--last") == 0 && i + 1 < argc) {
            if (elms_parse_duration(argv[++i], &last_s) != 0 || last_s < 10 || last_s > 86400) {
                fprintf(stderr, "invalid --last duration (10s..24h)\n");
                return RC_USAGE;
            }
        } else if (strcmp(argv[i], "--points") == 0 && i + 1 < argc) {
            points = atol(argv[++i]);
            if (points < 10 || points > 600) {
                fprintf(stderr, "--points must be 10..600\n");
                return RC_USAGE;
            }
        } else {
            fprintf(stderr, "usage: history <metric> --last <dur> [--points N]\n");
            return RC_USAGE;
        }
    }

    int prc = probe_caps();
    if (prc != 0)
        return prc;
    if (!has_cap("history")) {
        fprintf(stderr, "unsupported: agent does not support history\n");
        return RC_UNSUPPORTED;
    }

    char req[160];
    elms_jw_t w;
    elms_jw_init(&w, req, sizeof(req));
    elms_jw_obj_begin(&w);
    elms_jw_kstr(&w, "metric", metric);
    elms_jw_kint(&w, "last_s", last_s);
    elms_jw_kint(&w, "max_points", points);
    elms_jw_obj_end(&w);
    if (elms_jw_finish(&w) < 0)
        return RC_USAGE;

    int n = 0;
    int rc = ask(ELMS_MSG_GET_HISTORY, req, &n);
    if (rc != 0 || g_raw)
        return rc;

    char unit[24];
    js(0, "unit", unit, sizeof(unit));
    long long cnt = ji(0, "count", 0);
    double vmin = jd(0, "min", 0), vavg = jd(0, "avg", 0), vmax = jd(0, "max", 0);
    printf("%s  last %llds  %lld points  min %.1f  avg %.1f  max %.1f  %s%s\n",
           metric, last_s, cnt, vmin, vavg, vmax, unit,
           jb(0, "truncated_range") ? "  (partial)" : "");

    int a = jarr(0, "points");
    if (a >= 0 && g_tok[a].size > 0) {
        static const char *const bars = " _.-~^#";
        double span = vmax - vmin;
        printf("     ");
        for (int i = 0, e = a + 1; i < g_tok[a].size; i++, e = g_tok[e].next) {
            if (g_tok[e].type == ELMS_JT_ARR && g_tok[e].size >= 2) {
                int vtok = g_tok[e + 1].next;
                double val = 0;
                if (elms_json_dbl(RS, g_tok, vtok, &val) == 0) {
                    int idx = (span <= 1e-9) ? 3 : (int)(((val - vmin) / span) * 6.0 + 0.5);
                    if (idx < 0) idx = 0;
                    if (idx > 6) idx = 6;
                    putchar(bars[idx]);
                }
            }
        }
        putchar('\n');
    }
    return 0;
}

static int cmd_faults(int argc, char **argv)
{
    int all = 0;
    long limit = 50;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--all") == 0)
            all = 1;
        else if (strcmp(argv[i], "--limit") == 0 && i + 1 < argc) {
            limit = atol(argv[++i]);
            if (limit < 1 || limit > 100) {
                fprintf(stderr, "--limit must be 1..100\n");
                return RC_USAGE;
            }
        } else {
            fprintf(stderr, "usage: faults [--all] [--limit N]\n");
            return RC_USAGE;
        }
    }

    int prc = probe_caps();
    if (prc != 0)
        return prc;
    if (!has_cap("faults")) {
        fprintf(stderr, "unsupported: agent does not support faults\n");
        return RC_UNSUPPORTED;
    }

    char req[128];
    snprintf(req, sizeof(req), "{\"active\":%s,\"limit\":%ld}", all ? "false" : "true", limit);

    int n = 0;
    int rc = ask(ELMS_MSG_GET_FAULTS, req, &n);
    if (rc != 0 || g_raw)
        return rc;

    int a = jarr(0, "faults");
    if (a < 0 || g_tok[a].size == 0) {
        printf("no %sfaults\n", all ? "" : "active ");
        return 0;
    }

    long long now = (long long)time(NULL);
    printf("%-4s %-9s %-16s %-22s %-6s %-6s %s\n", "ID", "SEV", "STATE", "KEY", "AGE", "COUNT", "DETAIL");
    for (int i = 0, e = a + 1; i < g_tok[a].size; i++, e = g_tok[e].next) {
        char sev[16], st[24], key[64], det[100], age[16];
        js(e, "severity", sev, sizeof(sev));
        js(e, "state", st, sizeof(st));
        js(e, "key", key, sizeof(key));
        js(e, "detail", det, sizeof(det));
        fmt_age(now - ji(e, "opened_ts", now), age, sizeof(age));
        printf("%-4lld %-9s %-16s %-22.22s %-6s %-6lld %s\n",
               ji(e, "id", 0), sev, st, key, age, ji(e, "count", 1), det);
    }
    return 0;
}

static int cmd_run(int argc, char **argv)
{
    if (argc != 2) {
        fprintf(stderr, "usage: run <name | --list>\n");
        return RC_USAGE;
    }
    if (strcmp(argv[1], "--list") == 0) {
        size_t n = 0;
        const elms_diag_entry_t *tbl = elms_diag_table(&n);
        printf("%-16s %-10s %s\n", "NAME", "MIN ROLE", "DESCRIPTION");
        for (size_t i = 0; i < n; i++) {
            const char *rname = (tbl[i].min_role >= 3) ? "admin" : "operator";
            printf("%-16s %-10s %s\n", tbl[i].name, rname, tbl[i].desc);
        }
        return 0;
    }

    int prc = probe_caps();
    if (prc != 0)
        return prc;
    if (!has_cap("diag")) {
        fprintf(stderr, "unsupported: agent does not support diagnostics\n");
        return RC_UNSUPPORTED;
    }

    char req[128];
    elms_jw_t w;
    elms_jw_init(&w, req, sizeof(req));
    elms_jw_obj_begin(&w);
    elms_jw_kstr(&w, "name", argv[1]);
    elms_jw_obj_end(&w);
    if (elms_jw_finish(&w) < 0)
        return RC_USAGE;

    int n = 0;
    int rc = ask(ELMS_MSG_RUN_DIAG, req, &n);
    if (rc != 0 || g_raw)
        return rc;

    int vout = elms_json_get(RS, g_tok, 0, "output");
    if (vout >= 0 && g_tok[vout].type == ELMS_JT_STR) {
        int len = g_tok[vout].end - g_tok[vout].start;
        char *out = malloc((size_t)len + 2);
        if (out != NULL) {
            if (elms_json_str(RS, g_tok, vout, out, (size_t)len + 1) == 0 && out[0] != '\0') {
                fputs(out, stdout);
                if (out[strlen(out) - 1] != '\n')
                    putchar('\n');
            }
            free(out);
        }
    }

    long long exit_c = ji(0, "exit", 0);
    long long sig = ji(0, "signal", 0);
    int tout = jb(0, "timed_out");
    int trunc = jb(0, "truncated");
    if (trunc)
        fprintf(stderr, "(output truncated to %lld bytes)\n", ji(0, "bytes", 0));
    if (tout) {
        fprintf(stderr, "diagnostic timed out\n");
        return RC_REQUEST;
    }
    if (sig != 0) {
        fprintf(stderr, "diagnostic killed by signal %lld\n", sig);
        return RC_REMOTE;
    }
    if (exit_c != 0) {
        fprintf(stderr, "diagnostic exited with code %lld\n", exit_c);
        return RC_REMOTE;
    }
    return 0;
}

static int cmd_summary(const char *dev_label)
{
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);

    int n1 = 0;
    int rc = ask_internal(ELMS_MSG_HELLO, "{\"client\":\"elms-cli\",\"proto\":1}", &n1, 0);
    if (rc != 0)
        return rc;
    char *info_json = strdup(RS);
    if (info_json == NULL)
        return RC_REQUEST;

    int n2 = 0;
    rc = ask_internal(ELMS_MSG_GET_SYSINFO, NULL, &n2, 0);
    if (rc != 0) {
        free(info_json);
        return rc;
    }
    char *sys_json = strdup(RS);
    if (sys_json == NULL) {
        free(info_json);
        return RC_REQUEST;
    }

    int n3 = 0;
    char *faults_json = NULL;
    int frc = ask_internal(ELMS_MSG_GET_FAULTS, "{\"active\":true,\"limit\":50}", &n3, 0);
    if (frc == 0)
        faults_json = strdup(RS);

    clock_gettime(CLOCK_MONOTONIC, &t1);
    long long lat_ms = (long long)(t1.tv_sec - t0.tv_sec) * 1000LL +
                       (long long)(t1.tv_nsec - t0.tv_nsec) / 1000000LL;

    char dev_esc[64];
    elms_jw_t w;
    elms_jw_init(&w, dev_esc, sizeof(dev_esc));
    elms_jw_str(&w, dev_label);
    (void)elms_jw_finish(&w);

    printf("{\"device\":%s,\"latency_ms\":%lld,\"info\":%s,\"sys\":%s,\"faults\":%s}\n",
           dev_esc, lat_ms, info_json, sys_json, faults_json != NULL ? faults_json : "null");

    free(faults_json);
    free(sys_json);
    free(info_json);
    return 0;
}

static int cmd_watch(int argc, char **argv)
{
    long secs = (argc > 1) ? atol(argv[1]) : 0;
    long long end = secs > 0 ? elms_now_ms() + secs * 1000 : 0;

    if (!elms_link_connected(g_link)) {
        int crc = ensure_connected(5000);
        if (crc != RC_OK) {
            fprintf(stderr, "cannot connect to the agent\n");
            return crc;
        }
    }
    printf("watching events%s (Ctrl+C to stop)\n", secs > 0 ? " for a while" : "");
    while (end == 0 || elms_now_ms() < end) {
        if (elms_link_wait(g_link, 1000) == ELMS_LINK_CLOSED) {
            printf("connection lost, reconnecting...\n");
            if (ensure_connected(30000) != RC_OK)
                return RC_CONNECT;
            printf("reconnected\n");
        }
    }
    return 0;
}

static int cmd_ping(int argc, char **argv)
{
    int count = (argc > 1) ? atoi(argv[1]) : 5, ok = 0;
    double sum = 0, min = 1e9, max = 0;
    uint8_t buf[64];
    uint32_t n;

    if (!elms_link_connected(g_link)) {
        int crc = ensure_connected(5000);
        if (crc != RC_OK) {
            fprintf(stderr, "cannot connect to the agent\n");
            return crc;
        }
    }
    for (int i = 1; i <= count; i++) {
        struct timespec a, b;

        clock_gettime(CLOCK_MONOTONIC, &a);
        int rc = elms_link_request(g_link, ELMS_MSG_PING, "ping", 4, buf, sizeof(buf), &n);
        clock_gettime(CLOCK_MONOTONIC, &b);
        if (rc == ELMS_LINK_OK) {
            double ms = (double)(b.tv_sec - a.tv_sec) * 1000.0 + (double)(b.tv_nsec - a.tv_nsec) / 1e6;
            printf("seq %d: %.2f ms\n", i, ms);
            sum += ms;
            ok++;
            if (ms < min) min = ms;
            if (ms > max) max = ms;
        } else {
            printf("seq %d: %s\n", i, elms_link_strerror(rc));
        }
        usleep(200000);
    }
    if (ok > 0)
        printf("%d/%d replies, min %.2f / avg %.2f / max %.2f ms\n", ok, count, min, sum / ok, max);
    return ok > 0 ? 0 : RC_REQUEST;
}

static void on_event(const elms_msg_t *m, void *arg)
{
    elms_jtok_t tk[24];
    const char *s = (const char *)m->payload;
    char sev[16], src[16], msg[160];
    long long id = 0;
    struct timespec ts;
    struct tm tm;
    int v;

    (void)arg;
    if (elms_json_parse(s, m->payload_len, tk, 24) < 1 || tk[0].type != ELMS_JT_OBJ)
        return;
    int vs = elms_json_get(s, tk, 0, "severity");
    int vr = elms_json_get(s, tk, 0, "source");
    int vm = elms_json_get(s, tk, 0, "msg");
    if (vs < 0 || elms_json_str(s, tk, vs, sev, sizeof(sev)) != 0) snprintf(sev, sizeof(sev), "?");
    if (vr < 0 || elms_json_str(s, tk, vr, src, sizeof(src)) != 0) snprintf(src, sizeof(src), "?");
    if (vm < 0 || elms_json_str(s, tk, vm, msg, sizeof(msg)) != 0) snprintf(msg, sizeof(msg), "?");
    if ((v = elms_json_get(s, tk, 0, "id")) >= 0)
        elms_json_int(s, tk, v, &id);

    clock_gettime(CLOCK_REALTIME, &ts);
    localtime_r(&ts.tv_sec, &tm);
    printf("[%02d:%02d:%02d.%03ld] #%lld %-8s %-5s %s\n", tm.tm_hour, tm.tm_min, tm.tm_sec,
           ts.tv_nsec / 1000000, id, sev, src, msg);
    fflush(stdout);
}

/* ---------- fleet and shell ---------- */

static int read_token_file(const char *path, char *out, size_t cap)
{
    char err[160];
    if (elms_fleet_check_secret_perms(path, err, sizeof(err)) != 0) {
        fprintf(stderr, "config error: %s\n", err);
        return -1;
    }
    FILE *tf = fopen(path, "r");
    if (tf == NULL) {
        fprintf(stderr, "cannot open token file '%s'\n", path);
        return -1;
    }
    if (fgets(out, (int)cap, tf) == NULL) {
        fclose(tf);
        return -1;
    }
    fclose(tf);
    out[strcspn(out, "\r\n")] = '\0';
    return 0;
}

static int run_fleet(const elms_fleet_t *fl, const char *fleet_path, int json_out)
{
    if (fl->n_dev == 0) {
        fprintf(stderr, "no devices configured in %s\n", fleet_path);
        return RC_CONFIG;
    }

    char self_exe[512];
    ssize_t sl = readlink("/proc/self/exe", self_exe, sizeof(self_exe) - 1);
    if (sl <= 0) {
        perror("readlink /proc/self/exe");
        return RC_CONFIG;
    }
    self_exe[sl] = '\0';

    pid_t pids[ELMS_FLEET_MAX_DEVICES];
    int pfds[ELMS_FLEET_MAX_DEVICES];
    char outbuf[ELMS_FLEET_MAX_DEVICES][65536];
    size_t outlen[ELMS_FLEET_MAX_DEVICES];
    int rc_child[ELMS_FLEET_MAX_DEVICES];
    int done[ELMS_FLEET_MAX_DEVICES];
    long long deadlines[ELMS_FLEET_MAX_DEVICES];

    memset(pids, 0, sizeof(pids));
    memset(outbuf, 0, sizeof(outbuf));
    memset(outlen, 0, sizeof(outlen));
    memset(done, 0, sizeof(done));

    for (int i = 0; i < fl->n_dev; i++) {
        const elms_fleet_dev_t *d = &fl->dev[i];
        char tok[132] = "";
        const char *env_tok = getenv("ELMS_TOKEN");
        if (d->token_file[0] != '\0') {
            if (read_token_file(d->token_file, tok, sizeof(tok)) != 0)
                return RC_CONFIG;
        } else if (env_tok != NULL) {
            snprintf(tok, sizeof(tok), "%s", env_tok);
        }

        int p[2];
        if (pipe2(p, O_CLOEXEC | O_NONBLOCK) != 0) {
            perror("pipe2");
            return RC_REQUEST;
        }

        fflush(NULL);
        pid_t pid = fork();
        if (pid < 0) {
            perror("fork");
            close(p[0]);
            close(p[1]);
            return RC_REQUEST;
        }
        if (pid == 0) {
            dup2(p[1], STDOUT_FILENO);
            close(p[0]);
            close(p[1]);
            if (tok[0] != '\0')
                setenv("ELMS_TOKEN", tok, 1);
            unsetenv("ELMS_TOKEN_FILE");
            char *args[] = { self_exe, "-F", (char *)fleet_path, (char *)d->name, "summary", NULL };
            execv(self_exe, args);
            _exit(RC_CONFIG);
        }
        explicit_bzero(tok, sizeof(tok));
        close(p[1]);
        pids[i] = pid;
        pfds[i] = p[0];
        rc_child[i] = RC_CONNECT;
        deadlines[i] = elms_now_ms() + d->timeout_ms + 2000;
    }

    int remaining = fl->n_dev;
    while (remaining > 0) {
        struct pollfd fds[ELMS_FLEET_MAX_DEVICES];
        int map[ELMS_FLEET_MAX_DEVICES];
        int nfds = 0;
        long long now = elms_now_ms();
        int wait_ms = 200;

        for (int i = 0; i < fl->n_dev; i++) {
            if (done[i])
                continue;
            if (now >= deadlines[i]) {
                kill(pids[i], SIGKILL);
                int st = 0;
                waitpid(pids[i], &st, 0);
                close(pfds[i]);
                done[i] = 1;
                rc_child[i] = RC_REQUEST;
                remaining--;
                continue;
            }
            long long left = deadlines[i] - now;
            if (left < wait_ms)
                wait_ms = (int)left;
            fds[nfds].fd = pfds[i];
            fds[nfds].events = POLLIN;
            map[nfds] = i;
            nfds++;
        }
        if (nfds == 0)
            break;

        int pr = poll(fds, (nfds_t)nfds, wait_ms);
        if (pr > 0) {
            for (int k = 0; k < nfds; k++) {
                int idx = map[k];
                if (fds[k].revents & (POLLIN | POLLHUP | POLLERR)) {
                    for (;;) {
                        size_t room = sizeof(outbuf[idx]) - 1 - outlen[idx];
                        if (room == 0)
                            break;
                        ssize_t r = read(pfds[idx], outbuf[idx] + outlen[idx], room);
                        if (r > 0) {
                            outlen[idx] += (size_t)r;
                            outbuf[idx][outlen[idx]] = '\0';
                        } else if (r == 0) {
                            int st = 0;
                            waitpid(pids[idx], &st, 0);
                            close(pfds[idx]);
                            done[idx] = 1;
                            rc_child[idx] = WIFEXITED(st) ? WEXITSTATUS(st) : RC_REQUEST;
                            remaining--;
                            break;
                        } else {
                            if (errno == EAGAIN || errno == EWOULDBLOCK)
                                break;
                            int st = 0;
                            waitpid(pids[idx], &st, 0);
                            close(pfds[idx]);
                            done[idx] = 1;
                            rc_child[idx] = RC_REQUEST;
                            remaining--;
                            break;
                        }
                    }
                }
            }
        }
    }

    int ok_cnt = 0;
    int same_err = -1;
    for (int i = 0; i < fl->n_dev; i++) {
        if (rc_child[i] == 0) {
            ok_cnt++;
        } else if (same_err == -1) {
            same_err = rc_child[i];
        } else if (same_err != rc_child[i]) {
            same_err = RC_PARTIAL;
        }
    }

    if (json_out) {
        putchar('[');
        for (int i = 0; i < fl->n_dev; i++) {
            if (i > 0) putchar(',');
            if (rc_child[i] == 0 && outlen[i] > 0) {
                outbuf[i][strcspn(outbuf[i], "\r\n")] = '\0';
                fputs(outbuf[i], stdout);
            } else {
                printf("{\"device\":\"%s\",\"online\":false,\"rc\":%d}", fl->dev[i].name, rc_child[i]);
            }
        }
        printf("]\n");
    } else {
        printf("%-10s %-8s %-6s %-6s %-7s %-10s %-12s %s\n",
               "DEVICE", "STATE", "CPU", "MEM", "TEMP", "UPTIME", "FAULTS", "LATENCY");
        for (int i = 0; i < fl->n_dev; i++) {
            const char *dname = fl->dev[i].name;
            if (rc_child[i] != 0 || outlen[i] == 0) {
                const char *why = (rc_child[i] == RC_TLS) ? "tls-err"
                                : (rc_child[i] == RC_AUTH) ? "auth-err"
                                : (rc_child[i] == RC_REQUEST) ? "timeout" : "offline";
                printf("%-10s %-8s %-6s %-6s %-7s %-10s %-12s %s\n",
                       dname, "offline", "-", "-", "-", "-", "-", why);
                continue;
            }
            const char *s = outbuf[i];
            int nt = elms_json_parse(s, outlen[i], g_tok, TOK_MAX);
            if (nt < 1) {
                printf("%-10s %-8s %-6s %-6s %-7s %-10s %-12s %s\n",
                       dname, "offline", "-", "-", "-", "-", "-", "bad-reply");
                continue;
            }
            long long lat = 0;
            int vlat = elms_json_get(s, g_tok, 0, "latency_ms");
            if (vlat >= 0) (void)elms_json_int(s, g_tok, vlat, &lat);

            double cpu = 0, mem = 0, temp = -1;
            long long up_s = 0, fact = 0;
            int vsys = elms_json_get(s, g_tok, 0, "sys");
            if (vsys >= 0 && g_tok[vsys].type == ELMS_JT_OBJ) {
                int vc = elms_json_get(s, g_tok, vsys, "cpu_percent");
                int vm = elms_json_get(s, g_tok, vsys, "mem_percent");
                int vt = elms_json_get(s, g_tok, vsys, "temp_c");
                int vu = elms_json_get(s, g_tok, vsys, "uptime_s");
                if (vc >= 0) (void)elms_json_dbl(s, g_tok, vc, &cpu);
                if (vm >= 0) (void)elms_json_dbl(s, g_tok, vm, &mem);
                if (vt >= 0 && g_tok[vt].type == ELMS_JT_NUM) (void)elms_json_dbl(s, g_tok, vt, &temp);
                if (vu >= 0) (void)elms_json_int(s, g_tok, vu, &up_s);
            }
            int vf = elms_json_get(s, g_tok, 0, "faults");
            if (vf >= 0 && g_tok[vf].type == ELMS_JT_OBJ) {
                int va = elms_json_get(s, g_tok, vf, "active_count");
                if (va >= 0) (void)elms_json_int(s, g_tok, va, &fact);
            }

            char cbuf[16], mbuf[16], tbuf[16], ubuf[20], fbuf[20], lbuf[16];
            snprintf(cbuf, sizeof(cbuf), "%.1f%%", cpu);
            snprintf(mbuf, sizeof(mbuf), "%.0f%%", mem);
            if (temp >= 0) snprintf(tbuf, sizeof(tbuf), "%.1fC", temp);
            else snprintf(tbuf, sizeof(tbuf), "-");
            fmt_uptime(up_s, ubuf, sizeof(ubuf));
            if (fact > 0) snprintf(fbuf, sizeof(fbuf), "%lld active", fact);
            else snprintf(fbuf, sizeof(fbuf), "none");
            snprintf(lbuf, sizeof(lbuf), "%lld ms", lat);

            printf("%-10s %-8s %-6s %-6s %-7s %-10s %-12s %s\n",
                   dname, "online", cbuf, mbuf, tbuf, ubuf, fbuf, lbuf);
        }
    }

    if (ok_cnt == fl->n_dev)
        return RC_OK;
    if (ok_cnt > 0)
        return RC_PARTIAL;
    return same_err > 0 ? same_err : RC_CONNECT;
}

static void log_shell_event(const char *dev, const char *user, const char *phase, long long dur_ms, int status)
{
    const char *home = getenv("HOME");
    if (home == NULL || home[0] == '\0')
        return;
    char d1[256], d2[256], d3[256], lp[280];
    snprintf(d1, sizeof(d1), "%s/.local", home);
    snprintf(d2, sizeof(d2), "%s/.local/state", home);
    snprintf(d3, sizeof(d3), "%s/.local/state/elms", home);
    (void)mkdir(d1, 0700);
    (void)mkdir(d2, 0700);
    (void)mkdir(d3, 0700);
    snprintf(lp, sizeof(lp), "%s/shell.log", d3);
    FILE *fp = fopen(lp, "a");
    if (fp == NULL)
        return;
    time_t now = time(NULL);
    if (strcmp(phase, "start") == 0)
        fprintf(fp, "ts=%lld event=start device=%s user=%s\n", (long long)now, dev, user);
    else
        fprintf(fp, "ts=%lld event=end device=%s user=%s duration_ms=%lld status=%d\n",
                (long long)now, dev, user, dur_ms, status);
    fclose(fp);
}

static int cmd_shell(const elms_fleet_dev_t *d)
{
    const char *ssh_bin = (access("/usr/bin/ssh", X_OK) == 0) ? "/usr/bin/ssh"
                        : (access("/bin/ssh", X_OK) == 0)     ? "/bin/ssh" : NULL;
    if (ssh_bin == NULL) {
        fprintf(stderr, "ssh binary not found\n");
        return RC_CONFIG;
    }
    if (!elms_fleet_valid_ssh_host(d->host) || !elms_fleet_valid_ssh_user(d->ssh_user)) {
        fprintf(stderr, "invalid ssh host or user\n");
        return RC_CONFIG;
    }

    char port_s[16];
    snprintf(port_s, sizeof(port_s), "%d", d->ssh_port > 0 ? d->ssh_port : 22);

    char *argv[16];
    int k = 0;
    argv[k++] = "ssh";
    argv[k++] = "-o"; argv[k++] = "StrictHostKeyChecking=yes";
    argv[k++] = "-o"; argv[k++] = "ServerAliveInterval=15";
    argv[k++] = "-o"; argv[k++] = "ServerAliveCountMax=3";
    if (d->ssh_port > 0 && d->ssh_port != 22) {
        argv[k++] = "-p";
        argv[k++] = port_s;
    }
    if (d->ssh_key[0] != '\0') {
        argv[k++] = "-i";
        argv[k++] = (char *)d->ssh_key;
    }
    argv[k++] = "-l";
    argv[k++] = (char *)d->ssh_user;
    argv[k++] = "--";
    argv[k++] = (char *)d->host;
    argv[k] = NULL;

    long long t0 = elms_now_ms();
    log_shell_event(d->name, d->ssh_user, "start", 0, 0);

    fflush(NULL);
    pid_t pid = fork();
    if (pid < 0) {
        perror("fork");
        return RC_REQUEST;
    }
    if (pid == 0) {
        execv(ssh_bin, argv);
        _exit(127);
    }
    int st = 0;
    (void)waitpid(pid, &st, 0);
    int code = WIFEXITED(st) ? WEXITSTATUS(st) : 128;
    log_shell_event(d->name, d->ssh_user, "end", elms_now_ms() - t0, code);
    return code;
}

/* ---------- main ---------- */

static void usage(FILE *f)
{
    fprintf(f,
        "usage: elms-cli [-p port] [-t timeout_ms] [-f token_file] [-k token] [-a ca.crt] [-c cli.crt] [-K cli.key] [-F fleet.conf] [-j] <host|device> <command> [args]\n"
        "       elms-cli [-F fleet.conf] [-j] fleet\n"
        "       elms-cli [-F fleet.conf] shell <device>\n\n"
        "  info                          device id, role, capabilities, cert expiry, faults\n"
        "  system-info                   CPU, RAM, temperature, load, uptime, disks\n"
        "  network                       interfaces, addresses, link state, traffic\n"
        "  processes [filter] [--sort pid|rss|cpu] [--limit N]\n"
        "  services                      allowlisted systemd services\n"
        "  service <start|stop|restart> <name.service>\n"
        "  logs [--severity S] [--limit N] [--since DUR]\n"
        "  history <metric> --last <dur> [--points N]\n"
        "  faults [--all] [--limit N]\n"
        "  run <name | --list>           run an allowlisted diagnostic\n"
        "  summary                       JSON summary (info, sys, faults)\n"
        "  fleet [--json]                status across all devices in fleet.conf\n"
        "  shell <device>                open SSH session to device\n"
        "  watch [seconds]               live events (default: until Ctrl+C)\n"
        "  ping [count]                  round-trip time\n");
}

static int resolve_ipv4(const char *host, char *out, size_t cap)
{
    struct in_addr a;
    struct addrinfo hints, *res;

    if (inet_pton(AF_INET, host, &a) == 1) {
        snprintf(out, cap, "%s", host);
        return 0;
    }
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, NULL, &hints, &res) != 0)
        return -1;
    inet_ntop(AF_INET, &((struct sockaddr_in *)res->ai_addr)->sin_addr, out, (socklen_t)cap);
    freeaddrinfo(res);
    return 0;
}

int main(int argc, char *argv[])
{
    int port = 0, timeout_ms = 0, opt;
    char host[256], ip[INET_ADDRSTRLEN];
    char token_buf[132] = {0};
    char default_fleet[256] = "";
    const char *home = getenv("HOME");
    if (home != NULL && home[0] != '\0')
        snprintf(default_fleet, sizeof(default_fleet), "%s/.config/elms/fleet.conf", home);

    const char *fleet_path = NULL;
    const char *token = getenv("ELMS_TOKEN");
    const char *token_file = getenv("ELMS_TOKEN_FILE");
    const char *ca_file = getenv("ELMS_CA");
    const char *cert_file = getenv("ELMS_CERT");
    const char *key_file = getenv("ELMS_KEY");

    while ((opt = getopt(argc, argv, "+p:t:f:k:a:c:K:F:jh")) != -1) {
        switch (opt) {
        case 'p': port = atoi(optarg); break;
        case 't': timeout_ms = atoi(optarg); break;
        case 'f': token_file = optarg; break;
        case 'k':
            fprintf(stderr, "warning: passing token via -k exposes it in ps; prefer ELMS_TOKEN or -f\n");
            token = optarg;
            break;
        case 'a': ca_file = optarg; break;
        case 'c': cert_file = optarg; break;
        case 'K': key_file = optarg; break;
        case 'F': fleet_path = optarg; break;
        case 'j': g_raw = 1; break;
        case 'h': usage(stdout); return 0;
        default:  usage(stderr); return RC_USAGE;
        }
    }

    if (argc - optind < 1) {
        usage(stderr);
        return RC_USAGE;
    }

    elms_fleet_t fleet;
    elms_fleet_defaults(&fleet);
    int have_fleet = 0;
    const char *use_fleet = (fleet_path != NULL) ? fleet_path
                          : (default_fleet[0] != '\0' && access(default_fleet, F_OK) == 0) ? default_fleet : NULL;
    if (use_fleet != NULL) {
        char ferr[200];
        if (elms_fleet_load(use_fleet, &fleet, ferr, sizeof(ferr)) != 0) {
            fprintf(stderr, "fleet config error: %s\n", ferr);
            return RC_CONFIG;
        }
        have_fleet = 1;
    }

    const char *arg1 = argv[optind];

    /* Top-level 'fleet' command */
    if (strcmp(arg1, "fleet") == 0) {
        int jout = g_raw;
        for (int i = optind + 1; i < argc; i++) {
            if (strcmp(argv[i], "--json") == 0) jout = 1;
            else {
                fprintf(stderr, "usage: elms-cli [-F fleet.conf] fleet [--json]\n");
                return RC_USAGE;
            }
        }
        if (!have_fleet) {
            fprintf(stderr, "fleet.conf not found (use -F or create ~/.config/elms/fleet.conf)\n");
            return RC_CONFIG;
        }
        return run_fleet(&fleet, use_fleet, jout);
    }

    /* Top-level 'shell <device>' command */
    if (strcmp(arg1, "shell") == 0) {
        if (argc - optind != 2) {
            fprintf(stderr, "usage: elms-cli [-F fleet.conf] shell <device>\n");
            return RC_USAGE;
        }
        if (!have_fleet) {
            fprintf(stderr, "fleet.conf not found\n");
            return RC_CONFIG;
        }
        const elms_fleet_dev_t *d = elms_fleet_find(&fleet, argv[optind + 1]);
        if (d == NULL) {
            fprintf(stderr, "unknown device '%s' in fleet.conf\n", argv[optind + 1]);
            return RC_CONFIG;
        }
        return cmd_shell(d);
    }

    if (strcmp(arg1, "run") == 0 && argc - optind == 2 && strcmp(argv[optind + 1], "--list") == 0)
        return cmd_run(2, argv + optind);

    if (argc - optind < 2) {
        usage(stderr);
        return RC_USAGE;
    }

    const char *dev_label = arg1;
    const elms_fleet_dev_t *fdev = have_fleet ? elms_fleet_find(&fleet, arg1) : NULL;
    if (fdev != NULL) {
        snprintf(host, sizeof(host), "%s", fdev->host);
        if (port == 0) port = fdev->port;
        if (timeout_ms == 0) timeout_ms = fdev->timeout_ms;
        if (token_file == NULL && fdev->token_file[0] != '\0') token_file = fdev->token_file;
        if (ca_file == NULL && fdev->ca[0] != '\0') ca_file = fdev->ca;
        if (cert_file == NULL && fdev->cert[0] != '\0') cert_file = fdev->cert;
        if (key_file == NULL && fdev->key[0] != '\0') key_file = fdev->key;
    } else {
        snprintf(host, sizeof(host), "%s", arg1);
        char *colon = strrchr(host, ':');
        if (colon != NULL && isdigit((unsigned char)colon[1])) {
            port = atoi(colon + 1);
            *colon = '\0';
        }
    }

    if (port == 0) port = 5555;
    if (timeout_ms == 0) timeout_ms = 5000;

    int cargc = argc - optind - 1;
    char **cargv = argv + optind + 1;
    const char *cmd = cargv[0];

    /* 'run --list' needs no network connection */
    if (strcmp(cmd, "run") == 0 && cargc == 2 && strcmp(cargv[1], "--list") == 0)
        return cmd_run(cargc, cargv);

    if (resolve_ipv4(host, ip, sizeof(ip)) != 0) {
        fprintf(stderr, "cannot resolve '%s'\n", host);
        return RC_CONNECT;
    }

    if ((token == NULL || token[0] == '\0') && token_file != NULL) {
        if (read_token_file(token_file, token_buf, sizeof(token_buf)) != 0)
            return RC_CONFIG;
        token = token_buf;
    }

    if (key_file != NULL && key_file[0] != '\0') {
        char kerr[160];
        if (elms_fleet_check_secret_perms(key_file, kerr, sizeof(kerr)) != 0) {
            fprintf(stderr, "config error: %s\n", kerr);
            return RC_CONFIG;
        }
    }

    elms_link_cfg_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.ip = ip;
    cfg.port = port;
    cfg.request_timeout_ms = timeout_ms;
    cfg.on_event = on_event;
    cfg.auth_token = token;
    cfg.ca_file = ca_file;
    cfg.cert_file = cert_file;
    cfg.key_file = key_file;
    g_tls_on = (ca_file != NULL || cert_file != NULL || key_file != NULL);
    cfg.tls_enabled = g_tls_on;

    g_link = elms_link_create(&cfg);
    if (g_link == NULL) {
        fprintf(stderr, g_tls_on ? "TLS certificate or key missing/unreadable\n" : "bad address or port\n");
        return g_tls_on ? RC_TLS : RC_USAGE;
    }

    int rc;
    if      (strcmp(cmd, "info") == 0)        rc = cmd_info();
    else if (strcmp(cmd, "system-info") == 0) rc = cmd_sysinfo();
    else if (strcmp(cmd, "network") == 0)     rc = cmd_network();
    else if (strcmp(cmd, "processes") == 0)   rc = cmd_processes(cargc, cargv);
    else if (strcmp(cmd, "services") == 0)    rc = cmd_services();
    else if (strcmp(cmd, "service") == 0)     rc = cmd_service(cargc, cargv);
    else if (strcmp(cmd, "logs") == 0)        rc = cmd_logs(cargc, cargv);
    else if (strcmp(cmd, "history") == 0)     rc = cmd_history(cargc, cargv);
    else if (strcmp(cmd, "faults") == 0)      rc = cmd_faults(cargc, cargv);
    else if (strcmp(cmd, "run") == 0)         rc = cmd_run(cargc, cargv);
    else if (strcmp(cmd, "summary") == 0)     rc = cmd_summary(dev_label);
    else if (strcmp(cmd, "watch") == 0)       rc = cmd_watch(cargc, cargv);
    else if (strcmp(cmd, "ping") == 0)        rc = cmd_ping(cargc, cargv);
    else {
        fprintf(stderr, "unknown command '%s'\n\n", cmd);
        usage(stderr);
        rc = RC_USAGE;
    }

    explicit_bzero(token_buf, sizeof(token_buf));
    elms_link_destroy(g_link);
    return rc;
}
