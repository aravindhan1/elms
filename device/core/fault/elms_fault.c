#define _GNU_SOURCE
#include "elms_fault.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct elms_faults {
    elms_fault_t e[ELMS_FAULTS_TOTAL_MAX];
    int n;
    uint32_t next_id, seq, max_kb, perr;
    char path[256];
    FILE *fp;
    int replaying;
    elms_fault_hook hook;
    void *arg;
};

int elms_fault_key_ok(const char *k)
{
    if (!k) return 0;
    size_t n = strlen(k);
    if (n < 1 || n > 63) return 0;
    for (size_t i = 0; i < n; i++) {
        char c = k[i];
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
              c == '.' || c == '_' || c == ':' || c == '/' || c == '@' || c == '-')) return 0;
    }
    return 1;
}

elms_faults_t *elms_faults_create(const char *path, uint32_t max_kb, elms_fault_hook hook, void *arg)
{
    elms_faults_t *f = calloc(1, sizeof *f);
    if (!f) return NULL;
    f->next_id = 1; f->max_kb = max_kb ? max_kb : 256; f->hook = hook; f->arg = arg;
    if (path) {
        if (strlen(path) >= sizeof f->path - 3) { free(f); return NULL; }
        strcpy(f->path, path);
    }
    return f;
}

void elms_faults_destroy(elms_faults_t *f)
{
    if (!f) return;
    if (f->fp) { fflush(f->fp); fsync(fileno(f->fp)); fclose(f->fp); }
    free(f);
}

static int is_open(const elms_fault_t *x) { return x->state != ELMS_FS_RESOLVED; }

static elms_fault_t *find_open(elms_faults_t *f, const char *key)
{
    for (int i = f->n - 1; i >= 0; i--)
        if (is_open(&f->e[i]) && !strcmp(f->e[i].key, key)) return &f->e[i];
    return NULL;
}

static elms_fault_t *find_id(elms_faults_t *f, uint32_t id)
{
    for (int i = 0; i < f->n; i++) if (f->e[i].id == id) return &f->e[i];
    return NULL;
}

static int open_count(const elms_faults_t *f)
{
    int c = 0;
    for (int i = 0; i < f->n; i++) if (is_open(&f->e[i])) c++;
    return c;
}

static void esc(char *dst, size_t n, const char *s)
{
    size_t o = 0;
    for (; *s && o + 3 < n; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') { dst[o++] = '\\'; dst[o++] = (char)c; }
        else if (c < 0x20 || c >= 0x7f) dst[o++] = '?';
        else dst[o++] = (char)c;
    }
    dst[o] = 0;
}

static int open_file(elms_faults_t *f)
{
    if (f->fp) return 0;
    if (!f->path[0]) return -1;
    f->fp = fopen(f->path, "a");
    return f->fp ? 0 : -1;
}

static int write_line(elms_faults_t *f, const char *ev, const elms_fault_t *x, uint32_t ts)
{
    char d[200];
    esc(d, sizeof d, x->detail);
    if (open_file(f) != 0) return -1;
    int r = fprintf(f->fp, "{\"seq\":%u,\"ts\":%u,\"id\":%u,\"key\":\"%s\",\"ev\":\"%s\",\"sev\":%u,\"cnt\":%u,\"detail\":\"%s\"}\n",
                    ++f->seq, ts, x->id, x->key, ev, x->sev, x->count, d);
    if (r < 0 || fflush(f->fp) != 0 || fsync(fileno(f->fp)) != 0) return -1;
    return 0;
}

static void rotate(elms_faults_t *f)
{
    char old[sizeof f->path + 3];
    long sz = f->fp ? ftell(f->fp) : 0;
    if (sz < 0 || (uint32_t)(sz / 1024) < f->max_kb) return;
    fclose(f->fp); f->fp = NULL;
    snprintf(old, sizeof old, "%s.1", f->path);
    if (rename(f->path, old) != 0) { f->perr++; return; }
    for (int i = 0; i < f->n; i++)
        if (is_open(&f->e[i]) && write_line(f, "open", &f->e[i], f->e[i].updated_ts) != 0) { f->perr++; break; }
}

static void persist(elms_faults_t *f, const char *ev, const elms_fault_t *x, uint32_t ts)
{
    if (f->replaying || !f->path[0]) return;
    if (write_line(f, ev, x, ts) != 0) { f->perr++; return; }
    rotate(f);
}

static void emit(elms_faults_t *f, const char *ev, elms_fault_t *x, uint32_t now)
{
    persist(f, ev, x, now);
    if (f->hook && !f->replaying) f->hook(x, ev, f->arg);
}

static int jnum(const char *l, const char *k, long *out)
{
    char pat[16];
    snprintf(pat, sizeof pat, "\"%s\":", k);
    const char *p = strstr(l, pat);
    if (!p) return -1;
    p += strlen(pat);
    char *e;
    errno = 0;
    long v = strtol(p, &e, 10);
    if (e == p || errno) return -1;
    *out = v;
    return 0;
}

static int jstr(const char *l, const char *k, char *out, size_t n)
{
    char pat[16];
    snprintf(pat, sizeof pat, "\"%s\":\"", k);
    const char *p = strstr(l, pat);
    if (!p) return -1;
    p += strlen(pat);
    size_t o = 0;
    while (*p && *p != '"') {
        if (*p == '\\') { p++; if (!*p) return -1; }
        if (o + 1 >= n) return -1;
        out[o++] = *p++;
    }
    if (*p != '"') return -1;
    out[o] = 0;
    return 0;
}

static int apply_line(elms_faults_t *f, const char *l)
{
    long ts, id, sev, cnt;
    char key[64], ev[16], detail[96];
    if (jnum(l, "ts", &ts) || jnum(l, "id", &id) || jnum(l, "sev", &sev) || jnum(l, "cnt", &cnt) ||
        jstr(l, "key", key, sizeof key) || jstr(l, "ev", ev, sizeof ev) || jstr(l, "detail", detail, sizeof detail))
        return -1;
    if (id < 1 || sev < 0 || sev > 3 || ts < 0 || cnt < 0 || !elms_fault_key_ok(key)) return -1;
    elms_fault_t *x = find_id(f, (uint32_t)id);
    if (!strcmp(ev, "open")) {
        if (!x) {
            if (f->n >= ELMS_FAULTS_TOTAL_MAX) return -1;
            x = &f->e[f->n++];
            memset(x, 0, sizeof *x);
            x->id = (uint32_t)id; strcpy(x->key, key); x->opened_ts = (uint32_t)ts;
        }
        x->state = ELMS_FS_NOTIFIED;
    } else if (!x) return -1;
    else if (!strcmp(ev, "escalate")) { }
    else if (!strcmp(ev, "recovering")) x->state = ELMS_FS_RECOVERING;
    else if (!strcmp(ev, "failed")) x->state = ELMS_FS_RECOVERY_FAILED;
    else if (!strcmp(ev, "resolved")) { x->state = ELMS_FS_RESOLVED; x->resolved_ts = (uint32_t)ts; }
    else return -1;
    x->sev = (uint8_t)sev; x->count = (uint32_t)cnt; x->updated_ts = (uint32_t)ts;
    strcpy(x->detail, detail);
    if ((uint32_t)id >= f->next_id) f->next_id = (uint32_t)id + 1;
    return 0;
}

static int replay_file(elms_faults_t *f, const char *path)
{
    FILE *r = fopen(path, "r");
    int skipped = 0;
    if (!r) return 0;
    char line[512];
    while (fgets(line, sizeof line, r)) {
        size_t n = strlen(line);
        if (n == sizeof line - 1 && line[n - 1] != '\n') {
            int c; while ((c = fgetc(r)) != EOF && c != '\n') ;
            skipped++; continue;
        }
        if (n == 0 || line[0] == '\n') continue;
        if (apply_line(f, line) != 0) skipped++;
    }
    fclose(r);
    return skipped;
}

int elms_faults_load(elms_faults_t *f, uint32_t now)
{
    if (!f) return -1;
    if (!f->path[0]) return 0;
    char old[sizeof f->path + 3];
    snprintf(old, sizeof old, "%s.1", f->path);
    f->replaying = 1;
    int skipped = replay_file(f, old) + replay_file(f, f->path);
    f->replaying = 0;
    for (int i = 0; i < f->n; i++) {
        elms_fault_t *x = &f->e[i];
        if (!is_open(x)) continue;
        x->state = ELMS_FS_RESOLVED; x->resolved_ts = now; x->updated_ts = now;
        strcpy(x->detail, "agent-restart");
        persist(f, "resolved", x, now);
    }
    return skipped;
}

static void setd(elms_fault_t *x, const char *d)
{
    if (!d) return;
    strncpy(x->detail, d, sizeof x->detail - 1);
    x->detail[sizeof x->detail - 1] = 0;
}

int elms_fault_raise(elms_faults_t *f, const char *key, int sev, const char *detail, uint32_t now)
{
    if (!f || !elms_fault_key_ok(key) || sev < 0 || sev > 3) return -1;
    elms_fault_t *x = find_open(f, key);
    if (x) {
        x->count++; x->updated_ts = now; setd(x, detail);
        if (sev > x->sev) { x->sev = (uint8_t)sev; emit(f, "escalate", x, now); }
        return 0;
    }
    if (open_count(f) >= ELMS_FAULTS_OPEN_MAX) return -2;
    if (f->n >= ELMS_FAULTS_TOTAL_MAX) {
        int victim = -1;
        for (int i = 0; i < f->n; i++) if (!is_open(&f->e[i])) { victim = i; break; }
        if (victim < 0) return -2;
        memmove(&f->e[victim], &f->e[victim + 1], (size_t)(f->n - victim - 1) * sizeof f->e[0]);
        f->n--;
    }
    x = &f->e[f->n++];
    memset(x, 0, sizeof *x);
    x->id = f->next_id++;
    strcpy(x->key, key);
    x->sev = (uint8_t)sev; x->state = ELMS_FS_NOTIFIED;
    x->opened_ts = x->updated_ts = now; x->count = 1;
    setd(x, detail);
    emit(f, "open", x, now);
    return 0;
}

int elms_fault_recovering(elms_faults_t *f, const char *key, const char *detail, uint32_t now)
{
    if (!f || !elms_fault_key_ok(key)) return -1;
    elms_fault_t *x = find_open(f, key);
    if (!x) return -1;
    if (x->state == ELMS_FS_RECOVERING) return 1;
    x->state = ELMS_FS_RECOVERING; x->updated_ts = now; setd(x, detail);
    emit(f, "recovering", x, now);
    return 0;
}

int elms_fault_failed(elms_faults_t *f, const char *key, const char *detail, uint32_t now)
{
    if (!f || !elms_fault_key_ok(key)) return -1;
    elms_fault_t *x = find_open(f, key);
    if (!x) return -1;
    if (x->state == ELMS_FS_RECOVERY_FAILED) return 1;
    if (x->state != ELMS_FS_RECOVERING) return -1;
    x->state = ELMS_FS_RECOVERY_FAILED; x->updated_ts = now; setd(x, detail);
    emit(f, "failed", x, now);
    return 0;
}

int elms_fault_resolve(elms_faults_t *f, const char *key, const char *detail, uint32_t now)
{
    if (!f || !elms_fault_key_ok(key)) return -1;
    elms_fault_t *x = find_open(f, key);
    if (!x) return 1;
    x->state = ELMS_FS_RESOLVED; x->resolved_ts = x->updated_ts = now; setd(x, detail);
    emit(f, "resolved", x, now);
    return 0;
}

int elms_faults_list(const elms_faults_t *f, int active_only, uint32_t since_id, int limit, elms_fault_t *out, int max)
{
    if (!f || !out || max < 1) return -1;
    int w = 0;
    for (int i = 0; i < f->n && w < max && w < limit; i++) {
        if (f->e[i].id <= since_id) continue;
        if (active_only && !is_open(&f->e[i])) continue;
        out[w++] = f->e[i];
    }
    return w;
}

int elms_faults_active(const elms_faults_t *f, int *worst)
{
    int c = 0, w = -1;
    if (!f) return 0;
    for (int i = 0; i < f->n; i++)
        if (is_open(&f->e[i])) { c++; if (f->e[i].sev > w) w = f->e[i].sev; }
    if (worst) *worst = w;
    return c;
}

uint32_t elms_faults_last_id(const elms_faults_t *f) { return f ? f->next_id - 1 : 0; }
uint32_t elms_faults_persist_errors(const elms_faults_t *f) { return f ? f->perr : 0; }
