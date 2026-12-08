#define _GNU_SOURCE

#include "elms_config.h"
#include "elms_diag.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <ctype.h>
#include <libgen.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>
#include <string.h>

static int fail(char *err, size_t errlen, int line, const char *fmt, ...)
    __attribute__((format(printf, 4, 5)));

static int fail(char *err, size_t errlen, int line, const char *fmt, ...)
{
    if (err != NULL && errlen > 0) {
        char msg[160];
        va_list ap;

        va_start(ap, fmt);
        vsnprintf(msg, sizeof(msg), fmt, ap);
        va_end(ap);
        if (line > 0)
            snprintf(err, errlen, "line %d: %s", line, msg);
        else
            snprintf(err, errlen, "%s", msg);
    }
    return -1;
}

void elms_config_defaults(elms_config_t *c)
{
    memset(c, 0, sizeof(*c));
    snprintf(c->device_id, sizeof(c->device_id), "elms-device");
    c->port = 5555;
    c->sample_ms = 1000;
    c->idle_timeout_ms = 30000;
    c->max_clients = 8;
    snprintf(c->mounts[0], sizeof(c->mounts[0]), "/");
    c->n_mounts = 1;
    c->cpu_warn = 85;
    c->mem_warn = 80;
    c->disk_crit = 90;
    c->alert_samples = 5;
    c->auth_timeout_ms = 5000;
    c->svc_poll_s = 10;
    c->hist_samples = 3600;
    snprintf(c->faults_state_file, sizeof(c->faults_state_file), "/var/lib/elms/faults.jsonl");
    c->faults_max_kb = 256;
    c->rec_max_restarts = 3;
    c->rec_window_s = 300;
    c->rec_backoff_ms = 1000;
    c->rec_backoff_max_ms = 30000;
    c->rec_stable_s = 60;
}

static char *trim(char *s)
{
    while (*s == ' ' || *s == '\t' || *s == '\r')
        s++;
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r'))
        s[--n] = '\0';
    return s;
}

static int parse_long(const char *v, long lo, long hi, long *out)
{
    char *e;
    errno = 0;
    long x = strtol(v, &e, 10);
    if (v[0] == '\0' || errno != 0 || *e != '\0' || x < lo || x > hi)
        return -1;
    *out = x;
    return 0;
}

static int parse_pct(const char *v, double *out)
{
    char *e;
    errno = 0;
    double x = strtod(v, &e);
    if (v[0] == '\0' || errno != 0 || *e != '\0' || !isfinite(x) || x < 1 || x > 100)
        return -1;
    *out = x;
    return 0;
}

static int valid_device_id(const char *s)
{
    size_t n = strlen(s);
    if (n < 1 || n > 31)
        return 0;
    for (; *s != '\0'; s++)
        if (!isalnum((unsigned char)*s) && *s != '.' && *s != '_' && *s != '-')
            return 0;
    return 1;
}

static int valid_service(const char *n)
{
    size_t len = strlen(n);

    if (len < 9 || len > 63 || strcmp(n + len - 8, ".service") != 0 ||
        n[0] == '-' || n[0] == '.')
        return 0;
    for (size_t i = 0; i < len; i++) {
        char c = n[i];
        if (!isalnum((unsigned char)c) && c != '.' && c != '_' && c != '@' &&
            c != ':' && c != '-')
            return 0;
    }
    return 1;
}

static int valid_mount(const char *s)
{
    size_t n = strlen(s);
    if (n < 1 || n > 63 || s[0] != '/')
        return 0;
    for (; *s != '\0'; s++)
        if ((unsigned char)*s < 0x20 || (unsigned char)*s >= 0x7F)
            return 0;
    return 1;
}

static int valid_path(const char *s)
{
    size_t n = strlen(s);
    if (n < 2 || n > 200 || s[0] != '/')
        return 0;
    for (; *s != '\0'; s++)
        if ((unsigned char)*s < 0x20 || (unsigned char)*s >= 0x7F)
            return 0;
    return 1;
}

enum { S_NONE, S_AGENT, S_THRESH, S_DISKS, S_SERVICES, S_SECURITY, S_TLS,
       S_HISTORY, S_FAULTS, S_RECOVERY, S_DIAG };

#define NUM(field, lo, hi) \
    do { \
        long x_; \
        if (parse_long(val, (lo), (hi), &x_) != 0) \
            return fail(err, errlen, lineno, "%s must be a number %d..%d", \
                        key, (int)(lo), (int)(hi)); \
        c->field = (int)x_; \
    } while (0)

#define PCT(field) \
    do { \
        if (parse_pct(val, &c->field) != 0) \
            return fail(err, errlen, lineno, "%s must be a number 1..100", key); \
    } while (0)

int elms_config_parse(const char *text, elms_config_t *c, char *err, size_t errlen)
{
    int sec = S_NONE, lineno = 0, rec_line = 0;
    const char *p = text;

    elms_config_defaults(c);

    while (*p != '\0') {
        const char *eol = strchr(p, '\n');
        size_t n = (eol != NULL) ? (size_t)(eol - p) : strlen(p);
        char line[256];

        lineno++;
        if (n >= sizeof(line))
            return fail(err, errlen, lineno, "line too long");
        memcpy(line, p, n);
        line[n] = '\0';
        p += n;
        if (*p == '\n')
            p++;

        char *s = trim(line);
        if (*s == '\0' || *s == '#' || *s == ';')
            continue;

        if (*s == '[') {
            size_t l = strlen(s);
            if (s[l - 1] != ']')
                return fail(err, errlen, lineno, "bad section header");
            s[l - 1] = '\0';
            char *name = trim(s + 1);
            if      (strcmp(name, "agent") == 0)      sec = S_AGENT;
            else if (strcmp(name, "thresholds") == 0) sec = S_THRESH;
            else if (strcmp(name, "disks") == 0)      sec = S_DISKS;
            else if (strcmp(name, "services") == 0)   sec = S_SERVICES;
            else if (strcmp(name, "security") == 0)   sec = S_SECURITY;
            else if (strcmp(name, "tls") == 0)        sec = S_TLS;
            else if (strcmp(name, "history") == 0)    sec = S_HISTORY;
            else if (strcmp(name, "faults") == 0)     sec = S_FAULTS;
            else if (strcmp(name, "recovery") == 0)   sec = S_RECOVERY;
            else if (strcmp(name, "diag") == 0)       sec = S_DIAG;
            else return fail(err, errlen, lineno, "unknown section '%s'", name);
            continue;
        }

        char *eq = strchr(s, '=');
        if (eq == NULL)
            return fail(err, errlen, lineno, "expected key = value");
        *eq = '\0';
        char *key = trim(s);
        char *val = trim(eq + 1);
        if (*key == '\0')
            return fail(err, errlen, lineno, "empty key");
        if (sec == S_NONE)
            return fail(err, errlen, lineno, "key outside any section");

        if (sec == S_AGENT) {
            if (strcmp(key, "device_id") == 0) {
                if (!valid_device_id(val))
                    return fail(err, errlen, lineno, "device_id must be 1..31 of A-Z a-z 0-9 . _ -");
                snprintf(c->device_id, sizeof(c->device_id), "%s", val);
            } else if (strcmp(key, "bind") == 0) {
                struct in_addr tmp;
                if (*val != '\0' && inet_pton(AF_INET, val, &tmp) != 1)
                    return fail(err, errlen, lineno, "bind must be an IPv4 address or empty");
                snprintf(c->bind_ip, sizeof(c->bind_ip), "%s", val);
            }
            else if (strcmp(key, "listen_port") == 0)        NUM(port, 1, 65535);
            else if (strcmp(key, "sample_interval_ms") == 0) NUM(sample_ms, 100, 60000);
            else if (strcmp(key, "idle_timeout_ms") == 0)    NUM(idle_timeout_ms, 0, 3600000);
            else if (strcmp(key, "max_clients") == 0)        NUM(max_clients, 1, 64);
            else if (strcmp(key, "svc_poll_s") == 0)         NUM(svc_poll_s, 2, 300);
            else return fail(err, errlen, lineno, "unknown key '%s'", key);
        } else if (sec == S_THRESH) {
            if      (strcmp(key, "cpu_warn") == 0)      PCT(cpu_warn);
            else if (strcmp(key, "mem_warn") == 0)      PCT(mem_warn);
            else if (strcmp(key, "disk_crit") == 0)     PCT(disk_crit);
            else if (strcmp(key, "alert_samples") == 0) NUM(alert_samples, 1, 3600);
            else return fail(err, errlen, lineno, "unknown key '%s'", key);
        } else if (sec == S_DISKS) {
            char *save, *tok;

            if (strcmp(key, "mounts") != 0)
                return fail(err, errlen, lineno, "unknown key '%s'", key);
            c->n_mounts = 0;
            for (tok = strtok_r(val, ",", &save); tok != NULL; tok = strtok_r(NULL, ",", &save)) {
                char *m = trim(tok);
                if (*m == '\0')
                    continue;
                if (!valid_mount(m))
                    return fail(err, errlen, lineno, "bad mount path '%s'", m);
                if (c->n_mounts >= ELMS_CFG_MAX_MOUNTS)
                    return fail(err, errlen, lineno, "too many mounts (max %d)", ELMS_CFG_MAX_MOUNTS);
                snprintf(c->mounts[c->n_mounts++], sizeof(c->mounts[0]), "%s", m);
            }
            if (c->n_mounts == 0)
                return fail(err, errlen, lineno, "mounts is empty");
        } else if (sec == S_SERVICES) {
            char *save, *tok;
            unsigned bits = 0;
            int any = 0;

            if (!valid_service(key))
                return fail(err, errlen, lineno, "bad service name '%s'", key);
            for (int i = 0; i < c->n_services; i++)
                if (strcmp(c->svc_name[i], key) == 0)
                    return fail(err, errlen, lineno, "duplicate service '%s'", key);
            if (c->n_services >= ELMS_CFG_MAX_SERVICES)
                return fail(err, errlen, lineno, "too many services (max %d)", ELMS_CFG_MAX_SERVICES);

            for (tok = strtok_r(val, ",", &save); tok != NULL; tok = strtok_r(NULL, ",", &save)) {
                char *v = trim(tok);
                if (*v == '\0')
                    continue;
                any = 1;
                if      (strcmp(v, "status") == 0)  ;
                else if (strcmp(v, "start") == 0)   bits |= ELMS_CFG_SVC_START;
                else if (strcmp(v, "stop") == 0)    bits |= ELMS_CFG_SVC_STOP;
                else if (strcmp(v, "restart") == 0) bits |= ELMS_CFG_SVC_RESTART;
                else if (strcmp(v, "watch") == 0)   bits |= ELMS_CFG_SVC_WATCH;
                else return fail(err, errlen, lineno, "unknown verb '%s' (use status, start, stop, restart, watch)", v);
            }
            if (!any)
                return fail(err, errlen, lineno, "list at least 'status'");
            snprintf(c->svc_name[c->n_services], sizeof(c->svc_name[0]), "%s", key);
            c->svc_allowed[c->n_services++] = bits;
        } else if (sec == S_SECURITY) {
            if (strcmp(key, "allow_service_actions") == 0) {
                if (strcmp(val, "yes") == 0)       c->allow_service_actions = 1;
                else if (strcmp(val, "no") == 0)   c->allow_service_actions = 0;
                else return fail(err, errlen, lineno, "expected yes or no");
            } else if (strcmp(key, "auth_token") == 0) {
                if (strlen(val) != 64)
                    return fail(err, errlen, lineno, "auth_token must be exactly 64 hex chars");
                int all_zero = 1;
                for (size_t k = 0; k < 64; k++) {
                    if (!isxdigit((unsigned char)val[k]))
                        return fail(err, errlen, lineno, "auth_token must be hexadecimal");
                    if (val[k] != '0')
                        all_zero = 0;
                }
                if (all_zero)
                    return fail(err, errlen, lineno, "auth_token must not be all zeros");
                snprintf(c->auth_token, sizeof(c->auth_token), "%s", val);
            } else if (strcmp(key, "auth_timeout_ms") == 0) {
                NUM(auth_timeout_ms, 100, 60000);
            } else if (strcmp(key, "token_file") == 0) {
                if (!valid_path(val))
                    return fail(err, errlen, lineno, "token_file must be an absolute path");
                snprintf(c->token_file, sizeof(c->token_file), "%s", val);
            } else if (strcmp(key, "audit_log") == 0) {
                snprintf(c->audit_log, sizeof(c->audit_log), "%s", val);
            } else if (strcmp(key, "helper_sock") == 0) {
                snprintf(c->helper_sock, sizeof(c->helper_sock), "%s", val);
            } else {
                return fail(err, errlen, lineno, "unknown key '%s'", key);
            }
        } else if (sec == S_HISTORY) {
            if (strcmp(key, "samples") == 0)      NUM(hist_samples, 600, 86400);
            else return fail(err, errlen, lineno, "unknown key '%s'", key);
        } else if (sec == S_FAULTS) {
            if (strcmp(key, "state_file") == 0) {
                if (!valid_path(val))
                    return fail(err, errlen, lineno, "state_file must be an absolute path");
                snprintf(c->faults_state_file, sizeof(c->faults_state_file), "%s", val);
            }
            else if (strcmp(key, "max_file_kb") == 0) NUM(faults_max_kb, 16, 4096);
            else return fail(err, errlen, lineno, "unknown key '%s'", key);
        } else if (sec == S_RECOVERY) {
            if (strcmp(key, "auto_restart") == 0) {
                char *save, *tok;

                c->n_rec_units = 0;
                rec_line = lineno;
                for (tok = strtok_r(val, ",", &save); tok != NULL; tok = strtok_r(NULL, ",", &save)) {
                    char *u = trim(tok);
                    if (*u == '\0')
                        continue;
                    if (!valid_service(u))
                        return fail(err, errlen, lineno, "bad service name '%s'", u);
                    if (c->n_rec_units >= ELMS_CFG_MAX_REC)
                        return fail(err, errlen, lineno, "too many recovery units (max %d)", ELMS_CFG_MAX_REC);
                    snprintf(c->rec_unit[c->n_rec_units++], sizeof(c->rec_unit[0]), "%s", u);
                }
            }
            else if (strcmp(key, "max_restarts") == 0)    NUM(rec_max_restarts, 1, 20);
            else if (strcmp(key, "window_s") == 0)        NUM(rec_window_s, 10, 86400);
            else if (strcmp(key, "backoff_ms") == 0)      NUM(rec_backoff_ms, 100, 60000);
            else if (strcmp(key, "backoff_max_ms") == 0)  NUM(rec_backoff_max_ms, 100, 600000);
            else if (strcmp(key, "stable_s") == 0)        NUM(rec_stable_s, 5, 3600);
            else return fail(err, errlen, lineno, "unknown key '%s'", key);
        } else if (sec == S_DIAG) {
            char *save, *tok;
            size_t o = 0;

            if (strcmp(key, "enabled") != 0)
                return fail(err, errlen, lineno, "unknown key '%s'", key);
            c->diag_enabled[0] = '\0';
            for (tok = strtok_r(val, ",", &save); tok != NULL; tok = strtok_r(NULL, ",", &save)) {
                char *nm = trim(tok);
                size_t l = strlen(nm);
                if (l == 0)
                    continue;
                if (elms_diag_find(nm) == NULL)
                    return fail(err, errlen, lineno, "unknown diagnostic '%s'", nm);
                if (o + l + 2 > sizeof(c->diag_enabled))
                    return fail(err, errlen, lineno, "diagnostic list too long");
                if (o > 0)
                    c->diag_enabled[o++] = ',';
                memcpy(c->diag_enabled + o, nm, l);
                o += l;
                c->diag_enabled[o] = '\0';
            }
        } else {                                /* S_TLS */
            if (strcmp(key, "enabled") == 0) {
                if (strcmp(val, "yes") == 0)       c->tls_enabled = 1;
                else if (strcmp(val, "no") == 0)   c->tls_enabled = 0;
                else return fail(err, errlen, lineno, "expected yes or no");
            } else if (strcmp(key, "require_client_cert") == 0) {
                if (strcmp(val, "yes") == 0)       c->tls_require_client_cert = 1;
                else if (strcmp(val, "no") == 0)   c->tls_require_client_cert = 0;
                else return fail(err, errlen, lineno, "expected yes or no");
            } else if (strcmp(key, "ca_cert") == 0) {
                snprintf(c->tls_ca_cert, sizeof(c->tls_ca_cert), "%s", val);
            } else if (strcmp(key, "cert_file") == 0) {
                snprintf(c->tls_cert_file, sizeof(c->tls_cert_file), "%s", val);
            } else if (strcmp(key, "key_file") == 0) {
                snprintf(c->tls_key_file, sizeof(c->tls_key_file), "%s", val);
            } else {
                return fail(err, errlen, lineno, "unknown key '%s'", key);
            }
        }
    }
    if (c->token_file[0] != '\0' && c->auth_token[0] != '\0')
        return fail(err, errlen, 0, "token_file and auth_token cannot both be set");
    if (c->rec_backoff_max_ms < c->rec_backoff_ms)
        return fail(err, errlen, 0, "backoff_max_ms must be at least backoff_ms");
    for (int i = 0; i < c->n_rec_units; i++) {
        int j;

        for (j = 0; j < c->n_services; j++)
            if (strcmp(c->svc_name[j], c->rec_unit[i]) == 0)
                break;
        if (j == c->n_services)
            return fail(err, errlen, rec_line, "recovery unit '%s' is not listed in [services]", c->rec_unit[i]);
        if (!(c->svc_allowed[j] & ELMS_CFG_SVC_RESTART))
            return fail(err, errlen, rec_line, "recovery unit '%s' needs the restart verb in [services]", c->rec_unit[i]);
    }
    return 0;
}

int elms_config_check_perms(const char *path, char *err, size_t errlen)
{
    struct stat st, dst;
    char dcopy[256];
    if (path == NULL || stat(path, &st) != 0)
        return fail(err, errlen, 0, "cannot stat config file");
    if (st.st_uid != 0)
        return fail(err, errlen, 0, "config file must be owned by root");
    if ((st.st_mode & (S_IWGRP | S_IWOTH | S_IROTH)) != 0)
        return fail(err, errlen, 0, "config file must not be group/world writable or world readable (use 0640)");
    snprintf(dcopy, sizeof(dcopy), "%s", path);
    char *dir = dirname(dcopy);
    if (stat(dir, &dst) != 0 || dst.st_uid != 0 || (dst.st_mode & (S_IWGRP | S_IWOTH)) != 0)
        return fail(err, errlen, 0, "config directory must be owned by root and not group/world writable");
    return 0;
}

int elms_config_load(const char *path, elms_config_t *c, char *err, size_t errlen)
{
    static char text[16 * 1024 + 1];

    FILE *fp = fopen(path, "r");
    if (fp == NULL)
        return fail(err, errlen, 0, "cannot open %s: %s", path, strerror(errno));

    size_t n = fread(text, 1, sizeof(text) - 1, fp);
    int big = (n == sizeof(text) - 1) && (fgetc(fp) != EOF);
    fclose(fp);
    if (big)
        return fail(err, errlen, 0, "%s is too large (max 16 KB)", path);
    text[n] = '\0';
    if (memchr(text, '\0', n) != NULL)
        return fail(err, errlen, 0, "%s contains NUL bytes", path);
    return elms_config_parse(text, c, err, errlen);
}
