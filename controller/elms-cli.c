#define _GNU_SOURCE

#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <netdb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "elms_json.h"
#include "elms_link.h"

#define RESP_MAX 262144
#define TOK_MAX  40000
#define RS       ((const char *)g_resp)

enum { RC_OK = 0, RC_USAGE = 1, RC_CONNECT = 2, RC_REQUEST = 3, RC_REMOTE = 4, RC_BADREPLY = 5 };

static elms_link_t *g_link;
static int g_raw;
static uint8_t g_resp[RESP_MAX + 1];
static elms_jtok_t g_tok[TOK_MAX];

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
        if (elms_link_ensure(g_link, &retry) == ELMS_LINK_OK)
            return 0;
        if (elms_now_ms() + retry > end)
            return -1;
        usleep((useconds_t)retry * 1000);
    }
}

static void print_remote(uint32_t n)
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
}

/* Sends a request and parses the reply into g_tok (root = token 0). Returns 0 or an RC_*. */
static int ask(uint8_t type, const char *req, int *ntok)
{
    uint32_t n = 0;

    *ntok = 0;
    if (!elms_link_connected(g_link) && ensure_connected(5000) != 0) {
        fprintf(stderr, "cannot connect to the agent\n");
        return RC_CONNECT;
    }
    int rc = elms_link_request(g_link, type, req, req ? (uint32_t)strlen(req) : 0,
                               g_resp, RESP_MAX, &n);
    if (rc == ELMS_LINK_REMOTE) {
        print_remote(n);
        return RC_REMOTE;
    }
    if (rc != ELMS_LINK_OK) {
        fprintf(stderr, "request failed: %s\n", elms_link_strerror(rc));
        return RC_REQUEST;
    }
    g_resp[n] = '\0';
    if (g_raw) {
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

static void fmt_uptime(long long s, char *out, size_t cap)
{
    long long d = s / 86400, h = (s % 86400) / 3600, m = (s % 3600) / 60;

    if (d > 0)
        snprintf(out, cap, "%lldd %lldh %lldm", d, h, m);
    else
        snprintf(out, cap, "%lldh %lldm", h, m);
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
    char dev[40], ver[24], up[40];
    int n, rc = ask(ELMS_MSG_HELLO, "{\"client\":\"elms-cli\",\"proto\":1}", &n);

    if (rc != 0 || g_raw)
        return rc;
    js(0, "device_id", dev, sizeof(dev));
    js(0, "agent", ver, sizeof(ver));
    fmt_uptime(ji(0, "uptime_s", 0), up, sizeof(up));
    printf("Device ID:  %s\nAgent:      %s\nAgent up:   %s\nStatus:     ONLINE\n", dev, ver, up);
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
    char req[64];

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--severity") == 0 && i + 1 < argc)    minrank = sev_rank(argv[++i]);
        else if (strcmp(argv[i], "--limit") == 0 && i + 1 < argc)  limit = atol(argv[++i]);
        else {
            fprintf(stderr, "usage: logs [--severity info|warning|error|critical] [--limit N]\n");
            return RC_USAGE;
        }
    }
    snprintf(req, sizeof(req), "{\"limit\":%ld}", limit);
    rc = ask(ELMS_MSG_GET_LOGS, req, &n);
    if (rc != 0 || g_raw)
        return rc;
    a = jarr(0, "entries");
    for (int i = 0, e = a + 1; a >= 0 && i < g_tok[a].size; i++, e = g_tok[e].next) {
        char sev[16], src[16], msg[160], when[32];

        js(e, "severity", sev, sizeof(sev));
        if (sev_rank(sev) < minrank)
            continue;
        js(e, "source", src, sizeof(src));
        js(e, "msg", msg, sizeof(msg));
        fmt_time(ji(e, "ts", 0), when, sizeof(when));
        printf("%s  #%-5lld %-8s %-5s %s\n", when, ji(e, "id", 0), sev, src, msg);
    }
    return 0;
}

static void evstr(const char *s, const elms_jtok_t *tk, const char *k, char *out, size_t cap)
{
    int v = elms_json_get(s, tk, 0, k);
    if (v < 0 || elms_json_str(s, tk, v, out, cap) != 0)
        snprintf(out, cap, "?");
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
    evstr(s, tk, "severity", sev, sizeof(sev));
    evstr(s, tk, "source", src, sizeof(src));
    evstr(s, tk, "msg", msg, sizeof(msg));
    if ((v = elms_json_get(s, tk, 0, "id")) >= 0)
        elms_json_int(s, tk, v, &id);

    clock_gettime(CLOCK_REALTIME, &ts);         /* receive time, for latency measurements */
    localtime_r(&ts.tv_sec, &tm);
    printf("[%02d:%02d:%02d.%03ld] #%lld %-8s %-5s %s\n", tm.tm_hour, tm.tm_min, tm.tm_sec,
           ts.tv_nsec / 1000000, id, sev, src, msg);
    fflush(stdout);
}

static int cmd_watch(int argc, char **argv)
{
    long secs = (argc > 1) ? atol(argv[1]) : 0;
    long long end = secs > 0 ? elms_now_ms() + secs * 1000 : 0;

    if (!elms_link_connected(g_link) && ensure_connected(5000) != 0) {
        fprintf(stderr, "cannot connect to the agent\n");
        return RC_CONNECT;
    }
    printf("watching events%s (Ctrl+C to stop)\n", secs > 0 ? " for a while" : "");
    while (end == 0 || elms_now_ms() < end) {
        if (elms_link_wait(g_link, 1000) == ELMS_LINK_CLOSED) {
            printf("connection lost, reconnecting...\n");
            if (ensure_connected(30000) != 0)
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

    if (!elms_link_connected(g_link) && ensure_connected(5000) != 0) {
        fprintf(stderr, "cannot connect to the agent\n");
        return RC_CONNECT;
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

/* ---------- main ---------- */

static void usage(FILE *f)
{
    fprintf(f,
        "usage: elms-cli [-p port] [-t timeout_ms] [-f token_file] [-k token] [-a ca.crt] [-c cli.crt] [-K cli.key] [-j] <host[:port]> <command> [args]\n\n"
        "  info                          device id and agent version\n"
        "  system-info                   CPU, RAM, temperature, load, uptime, disks\n"
        "  network                       interfaces, addresses, link state, traffic\n"
        "  processes [filter] [--sort pid|rss|cpu] [--limit N]\n"
        "  services                      allowlisted systemd services\n"
        "  service <start|stop|restart> <name.service>\n"
        "  logs [--severity S] [--limit N]\n"
        "  watch [seconds]               live events (default: until Ctrl+C)\n"
        "  ping [count]                  round-trip time\n"
        "-j prints the agent's JSON reply unchanged. <host> may be a name (e.g. node1.local).\n");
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
    int port = 5555, timeout_ms = 5000, opt;
    char host[256], ip[INET_ADDRSTRLEN];
    char token_buf[132] = {0};
    const char *token = getenv("ELMS_TOKEN");
    const char *token_file = getenv("ELMS_TOKEN_FILE");
    const char *ca_file = getenv("ELMS_CA");
    const char *cert_file = getenv("ELMS_CERT");
    const char *key_file = getenv("ELMS_KEY");

    while ((opt = getopt(argc, argv, "+p:t:f:k:a:c:K:jh")) != -1) {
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
        case 'j': g_raw = 1; break;
        case 'h': usage(stdout); return 0;
        default:  usage(stderr); return RC_USAGE;
        }
    }
    if (argc - optind < 2) {
        usage(stderr);
        return RC_USAGE;
    }

    snprintf(host, sizeof(host), "%s", argv[optind]);
    char *colon = strrchr(host, ':');
    if (colon != NULL && isdigit((unsigned char)colon[1])) {
        port = atoi(colon + 1);
        *colon = '\0';
    }
    if (resolve_ipv4(host, ip, sizeof(ip)) != 0) {
        fprintf(stderr, "cannot resolve '%s'\n", host);
        return RC_CONNECT;
    }

    elms_link_cfg_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.ip = ip;
    cfg.port = port;
    cfg.request_timeout_ms = timeout_ms;
    cfg.on_event = on_event;
    if ((token == NULL || token[0] == '\0') && token_file != NULL) {
        FILE *tf = fopen(token_file, "r");
        if (tf != NULL) {
            if (fgets(token_buf, sizeof(token_buf), tf) != NULL) {
                token_buf[strcspn(token_buf, "\r\n")] = '\0';
                token = token_buf;
            }
            fclose(tf);
        }
    }
    cfg.auth_token = token;
    cfg.ca_file = ca_file;
    cfg.cert_file = cert_file;
    cfg.key_file = key_file;
    cfg.tls_enabled = (ca_file != NULL || cert_file != NULL || key_file != NULL);
    g_link = elms_link_create(&cfg);
    if (g_link == NULL) {
        fprintf(stderr, "bad address or port\n");
        return RC_USAGE;
    }

    int cargc = argc - optind - 1;
    char **cargv = argv + optind + 1;
    const char *cmd = cargv[0];
    int rc;

    if      (strcmp(cmd, "info") == 0)        rc = cmd_info();
    else if (strcmp(cmd, "system-info") == 0) rc = cmd_sysinfo();
    else if (strcmp(cmd, "network") == 0)     rc = cmd_network();
    else if (strcmp(cmd, "processes") == 0)   rc = cmd_processes(cargc, cargv);
    else if (strcmp(cmd, "services") == 0)    rc = cmd_services();
    else if (strcmp(cmd, "service") == 0)     rc = cmd_service(cargc, cargv);
    else if (strcmp(cmd, "logs") == 0)        rc = cmd_logs(cargc, cargv);
    else if (strcmp(cmd, "watch") == 0)       rc = cmd_watch(cargc, cargv);
    else if (strcmp(cmd, "ping") == 0)        rc = cmd_ping(cargc, cargv);
    else {
        fprintf(stderr, "unknown command '%s'\n\n", cmd);
        usage(stderr);
        rc = RC_USAGE;
    }

    elms_link_destroy(g_link);
    return rc;
}
