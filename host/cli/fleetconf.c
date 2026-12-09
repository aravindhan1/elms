#include "fleetconf.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static int ferr(char *err, size_t errlen, int line, const char *fmt, ...)
{
    if (err != NULL && errlen > 0) {
        int off = 0;
        if (line > 0)
            off = snprintf(err, errlen, "line %d: ", line);
        if (off < 0)
            off = 0;
        if ((size_t)off < errlen) {
            va_list ap;
            va_start(ap, fmt);
            vsnprintf(err + off, errlen - (size_t)off, fmt, ap);
            va_end(ap);
        }
    }
    return -1;
}

static char *trim(char *s)
{
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n')
        s++;
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r' || s[n - 1] == '\n'))
        s[--n] = '\0';
    return s;
}

static void expand_tilde(const char *val, char *out, size_t cap)
{
    if (val[0] == '~' && (val[1] == '/' || val[1] == '\0')) {
        const char *home = getenv("HOME");
        if (home != NULL && home[0] != '\0') {
            snprintf(out, cap, "%s%s", home, val + 1);
            return;
        }
    }
    snprintf(out, cap, "%s", val);
}

static int valid_dev_name(const char *s)
{
    size_t n = strlen(s);
    if (n < 1 || n > 16 || s[0] == '-')
        return 0;
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-'))
            return 0;
    }
    return 1;
}

int elms_fleet_valid_ssh_host(const char *s)
{
    if (s == NULL || s[0] == '\0' || s[0] == '-')
        return 0;
    for (size_t i = 0; s[i] != '\0'; i++) {
        unsigned char c = (unsigned char)s[i];
        if (!(isalnum(c) || c == '.' || c == '-' || c == ':'))
            return 0;
    }
    return 1;
}

int elms_fleet_valid_ssh_user(const char *s)
{
    if (s == NULL || s[0] == '\0' || s[0] == '-')
        return 0;
    for (size_t i = 0; s[i] != '\0'; i++) {
        unsigned char c = (unsigned char)s[i];
        if (!(isalnum(c) || c == '.' || c == '_' || c == '-'))
            return 0;
    }
    return 1;
}

void elms_fleet_defaults(elms_fleet_t *f)
{
    memset(f, 0, sizeof(*f));
    f->defaults.port = 5555;
    f->defaults.timeout_ms = 3000;
    f->defaults.ssh_port = 22;
    snprintf(f->defaults.ssh_user, sizeof(f->defaults.ssh_user), "pi");
}

static int apply_kv(elms_fleet_dev_t *d, const char *key, const char *val,
                    int lineno, char *err, size_t errlen)
{
    if (strcmp(key, "host") == 0) {
        if (!elms_fleet_valid_ssh_host(val) || strlen(val) >= sizeof(d->host))
            return ferr(err, errlen, lineno, "invalid host '%s'", val);
        snprintf(d->host, sizeof(d->host), "%s", val);
    } else if (strcmp(key, "port") == 0) {
        char *ep = NULL;
        long v = strtol(val, &ep, 10);
        if (ep == val || *ep != '\0' || v < 1 || v > 65535)
            return ferr(err, errlen, lineno, "port must be 1..65535");
        d->port = (int)v;
    } else if (strcmp(key, "timeout_ms") == 0) {
        char *ep = NULL;
        long v = strtol(val, &ep, 10);
        if (ep == val || *ep != '\0' || v < 500 || v > 30000)
            return ferr(err, errlen, lineno, "timeout_ms must be 500..30000");
        d->timeout_ms = (int)v;
    } else if (strcmp(key, "token_file") == 0) {
        expand_tilde(val, d->token_file, sizeof(d->token_file));
    } else if (strcmp(key, "ca") == 0) {
        expand_tilde(val, d->ca, sizeof(d->ca));
    } else if (strcmp(key, "cert") == 0) {
        expand_tilde(val, d->cert, sizeof(d->cert));
    } else if (strcmp(key, "key") == 0) {
        expand_tilde(val, d->key, sizeof(d->key));
    } else if (strcmp(key, "ssh_user") == 0) {
        if (!elms_fleet_valid_ssh_user(val) || strlen(val) >= sizeof(d->ssh_user))
            return ferr(err, errlen, lineno, "invalid ssh_user '%s'", val);
        snprintf(d->ssh_user, sizeof(d->ssh_user), "%s", val);
    } else if (strcmp(key, "ssh_port") == 0) {
        char *ep = NULL;
        long v = strtol(val, &ep, 10);
        if (ep == val || *ep != '\0' || v < 1 || v > 65535)
            return ferr(err, errlen, lineno, "ssh_port must be 1..65535");
        d->ssh_port = (int)v;
    } else if (strcmp(key, "ssh_key") == 0) {
        if (val[0] == '-')
            return ferr(err, errlen, lineno, "ssh_key cannot start with '-'");
        expand_tilde(val, d->ssh_key, sizeof(d->ssh_key));
    } else {
        return ferr(err, errlen, lineno, "unknown key '%s'", key);
    }
    return 0;
}

int elms_fleet_parse(const char *text, elms_fleet_t *f, char *err, size_t errlen)
{
    if (text == NULL || f == NULL)
        return ferr(err, errlen, 0, "bad argument");

    elms_fleet_defaults(f);
    char *copy = strdup(text);
    if (copy == NULL)
        return ferr(err, errlen, 0, "out of memory");

    elms_fleet_dev_t *cur = NULL;
    int in_defaults = 0;
    int lineno = 0;
    char *save = NULL;

    for (char *raw = strtok_r(copy, "\n", &save); raw != NULL; raw = strtok_r(NULL, "\n", &save)) {
        lineno++;
        char *line = trim(raw);
        if (line[0] == '\0' || line[0] == '#' || line[0] == ';')
            continue;

        if (line[0] == '[') {
            size_t l = strlen(line);
            if (line[l - 1] != ']') { int _rc = ferr(err, errlen, lineno, "unclosed section header"); free(copy); return _rc; }
            line[l - 1] = '\0';
            char *sec = trim(line + 1);
            if (strcmp(sec, "defaults") == 0) {
                in_defaults = 1;
                cur = &f->defaults;
            } else {
                in_defaults = 0;
                if (!valid_dev_name(sec)) { int _rc = ferr(err, errlen, lineno, "invalid device name '%s'", sec); free(copy); return _rc; }
                if (elms_fleet_find(f, sec) != NULL) { int _rc = ferr(err, errlen, lineno, "duplicate device '%s'", sec); free(copy); return _rc; }
                if (f->n_dev >= ELMS_FLEET_MAX_DEVICES) { int _rc = ferr(err, errlen, lineno, "too many devices (max %d)", ELMS_FLEET_MAX_DEVICES); free(copy); return _rc; }
                cur = &f->dev[f->n_dev++];
                *cur = f->defaults;
                snprintf(cur->name, sizeof(cur->name), "%s", sec);
                cur->host[0] = '\0';
            }
            continue;
        }

        if (cur == NULL) { int _rc = ferr(err, errlen, lineno, "key outside section"); free(copy); return _rc; }
        char *eq = strchr(line, '=');
        if (eq == NULL) { int _rc = ferr(err, errlen, lineno, "expected key = value"); free(copy); return _rc; }
        *eq = '\0';
        char *k = trim(line);
        char *v = trim(eq + 1);
        if (in_defaults && strcmp(k, "host") == 0) { int _rc = ferr(err, errlen, lineno, "host cannot be set in [defaults]"); free(copy); return _rc; }
        if (apply_kv(cur, k, v, lineno, err, errlen) != 0) { free(copy); return -1; }
    }
    free(copy);

    for (int i = 0; i < f->n_dev; i++) {
        if (f->dev[i].host[0] == '\0')
            return ferr(err, errlen, 0, "device '%s' is missing required key 'host'", f->dev[i].name);
    }
    return 0;
}

int elms_fleet_check_secret_perms(const char *path, char *err, size_t errlen)
{
    if (path == NULL || path[0] == '\0')
        return 0;
    struct stat st;
    if (stat(path, &st) != 0)
        return ferr(err, errlen, 0, "cannot stat '%s'", path);
    if ((st.st_mode & 0077) != 0)
        return ferr(err, errlen, 0, "'%s' must be mode 0600 (no group/world permissions)", path);
    return 0;
}

int elms_fleet_load(const char *path, elms_fleet_t *f, char *err, size_t errlen)
{
    struct stat st;
    if (stat(path, &st) != 0)
        return ferr(err, errlen, 0, "cannot stat '%s'", path);
    if ((st.st_mode & 0022) != 0)
        return ferr(err, errlen, 0, "'%s' must not be group or world writable", path);

    FILE *fp = fopen(path, "r");
    if (fp == NULL)
        return ferr(err, errlen, 0, "cannot open '%s'", path);
    char buf[16384];
    size_t n = fread(buf, 1, sizeof(buf) - 1, fp);
    fclose(fp);
    buf[n] = '\0';

    if (elms_fleet_parse(buf, f, err, errlen) != 0)
        return -1;

    for (int i = 0; i < f->n_dev; i++) {
        if (elms_fleet_check_secret_perms(f->dev[i].token_file, err, errlen) != 0)
            return -1;
        if (elms_fleet_check_secret_perms(f->dev[i].key, err, errlen) != 0)
            return -1;
    }
    return 0;
}

const elms_fleet_dev_t *elms_fleet_find(const elms_fleet_t *f, const char *name)
{
    if (f == NULL || name == NULL)
        return NULL;
    for (int i = 0; i < f->n_dev; i++) {
        if (strcmp(f->dev[i].name, name) == 0)
            return &f->dev[i];
    }
    return NULL;
}
