#define _GNU_SOURCE
#include "elms_roles.h"
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

#define LINE_MAX_CHARS 128
#define FILE_MAX 16384

const char *elms_role_name(elms_role_t r)
{
    switch (r) { case ELMS_ROLE_VIEWER: return "viewer"; case ELMS_ROLE_OPERATOR: return "operator";
                 case ELMS_ROLE_ADMIN: return "admin"; default: return "none"; }
}

int elms_role_from_name(const char *s, elms_role_t *out)
{
    if (!s || !out) return -1;
    if (!strcmp(s, "viewer")) *out = ELMS_ROLE_VIEWER;
    else if (!strcmp(s, "operator")) *out = ELMS_ROLE_OPERATOR;
    else if (!strcmp(s, "admin")) *out = ELMS_ROLE_ADMIN;
    else return -1;
    return 0;
}

int elms_hex_decode(const char *hex, size_t n, uint8_t *out)
{
    if (!hex || !out || (n & 1)) return -1;
    for (size_t i = 0; i < n; i += 2) {
        int v[2];
        for (int k = 0; k < 2; k++) {
            char c = hex[i + k];
            if (c >= '0' && c <= '9') v[k] = c - '0';
            else if (c >= 'a' && c <= 'f') v[k] = c - 'a' + 10;
            else return -1;
        }
        out[i / 2] = (uint8_t)(v[0] << 4 | v[1]);
    }
    return 0;
}

static int name_ok(const char *s, size_t n)
{
    if (n < 1 || n > ELMS_TOKEN_NAME_MAX) return 0;
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
              c == '.' || c == '_' || c == '-')) return 0;
    }
    return 1;
}

static void seterr(char *err, size_t len, int line, const char *msg)
{
    if (err && len) snprintf(err, len, "tokens line %d: %s", line, msg);
}

int elms_tokens_parse(const char *text, elms_tokens_t *out, char *err, size_t errlen)
{
    if (!text || !out) return -1;
    memset(out, 0, sizeof *out);
    int line = 0;
    const char *p = text;
    while (*p) {
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        const char *next = nl ? nl + 1 : p + len;
        line++;
        if (len > 0 && p[len - 1] == '\r') len--;
        if (len > LINE_MAX_CHARS) { seterr(err, errlen, line, "line too long"); return -1; }
        const char *s = p;
        p = next;
        if (len == 0 || s[0] == '#') continue;
        const char *c1 = memchr(s, ':', len);
        const char *c2 = c1 ? memchr(c1 + 1, ':', len - (size_t)(c1 + 1 - s)) : NULL;
        if (!c1 || !c2 || memchr(c2 + 1, ':', len - (size_t)(c2 + 1 - s))) {
            seterr(err, errlen, line, "expected role:token:name"); return -1;
        }
        char rolebuf[16];
        size_t rl = (size_t)(c1 - s);
        if (rl == 0 || rl >= sizeof rolebuf) { seterr(err, errlen, line, "bad role"); return -1; }
        memcpy(rolebuf, s, rl); rolebuf[rl] = 0;
        elms_token_t t;
        memset(&t, 0, sizeof t);
        if (elms_role_from_name(rolebuf, &t.role) != 0) { seterr(err, errlen, line, "bad role"); return -1; }
        if ((size_t)(c2 - c1 - 1) != 64 || elms_hex_decode(c1 + 1, 64, t.token) != 0) {
            seterr(err, errlen, line, "token must be 64 lowercase hex digits"); return -1;
        }
        size_t nlen = len - (size_t)(c2 + 1 - s);
        if (!name_ok(c2 + 1, nlen)) { seterr(err, errlen, line, "bad name"); return -1; }
        memcpy(t.name, c2 + 1, nlen);
        if (out->n >= ELMS_TOKENS_MAX) { seterr(err, errlen, line, "too many entries"); return -1; }
        for (int i = 0; i < out->n; i++) {
            if (!strcmp(out->e[i].name, t.name)) { seterr(err, errlen, line, "duplicate name"); return -1; }
            if (!memcmp(out->e[i].token, t.token, 32)) { seterr(err, errlen, line, "duplicate token"); return -1; }
        }
        out->e[out->n++] = t;
    }
    int admin = 0;
    for (int i = 0; i < out->n; i++) if (out->e[i].role == ELMS_ROLE_ADMIN) admin = 1;
    if (!admin) { seterr(err, errlen, line, "at least one admin entry is required"); return -1; }
    return 0;
}

int elms_tokens_load(const char *path, elms_tokens_t *out, char *err, size_t errlen)
{
    struct stat st;
    if (!path || !out) return -1;
    FILE *f = fopen(path, "r");
    if (!f) { if (err) snprintf(err, errlen, "cannot open token file"); return -1; }
    if (fstat(fileno(f), &st) != 0 || !S_ISREG(st.st_mode)) {
        fclose(f); if (err) snprintf(err, errlen, "token file is not a regular file"); return -1;
    }
    if (st.st_uid != 0 && st.st_uid != geteuid()) {
        fclose(f); if (err) snprintf(err, errlen, "token file must be owned by root or the agent user"); return -1;
    }
    if (st.st_mode & (S_IWGRP | S_IXGRP | S_IRWXO)) {
        fclose(f); if (err) snprintf(err, errlen, "token file mode too open (max 0640)"); return -1;
    }
    static char buf[FILE_MAX + 1];
    size_t n = fread(buf, 1, FILE_MAX + 1, f);
    fclose(f);
    if (n > FILE_MAX) { if (err) snprintf(err, errlen, "token file too large"); return -1; }
    buf[n] = 0;
    if (strlen(buf) != n) { if (err) snprintf(err, errlen, "token file contains a NUL byte"); return -1; }
    return elms_tokens_parse(buf, out, err, errlen);
}

int elms_tokens_legacy(const char *hex64, elms_tokens_t *out)
{
    if (!hex64 || !out || strlen(hex64) != 64) return -1;
    memset(out, 0, sizeof *out);
    if (elms_hex_decode(hex64, 64, out->e[0].token) != 0) return -1;
    out->e[0].role = ELMS_ROLE_ADMIN;
    strcpy(out->e[0].name, "legacy");
    out->n = 1;
    return 0;
}

int elms_tokens_match(const elms_tokens_t *t, const uint8_t token[32])
{
    int idx = -1;
    for (int i = 0; i < ELMS_TOKENS_MAX; i++) {
        unsigned diff = 0;
        for (int j = 0; j < 32; j++) diff |= (unsigned)(t->e[i].token[j] ^ token[j]);
        unsigned eq = ((diff - 1u) >> 8) & 1u;
        eq &= (unsigned)(i < t->n);
        int m = -(int)eq;
        idx = (i & m) | (idx & ~m);
    }
    return idx;
}

void elms_tokens_reconcile(const elms_tokens_t *o, const elms_tokens_t *n, int map[ELMS_TOKENS_MAX])
{
    for (int i = 0; i < ELMS_TOKENS_MAX; i++) {
        map[i] = -1;
        if (i >= o->n) continue;
        map[i] = elms_tokens_match(n, o->e[i].token);
    }
}

int elms_role_can(elms_role_t role, int type)
{
    if (type < 1 || type > ELMS_T_MAX) return 0;
    if (role == ELMS_ROLE_NONE) return 0;
    if (role == ELMS_ROLE_VIEWER && (type == ELMS_T_SERVICE_ACTION || type == ELMS_T_RUN_DIAG)) return 0;
    return 1;
}

int elms_role_can_action(elms_role_t role, int action)
{
    switch (role) {
    case ELMS_ROLE_ADMIN: return action >= 0 && action <= 2;
    case ELMS_ROLE_OPERATOR: return action == ELMS_ACT_START || action == ELMS_ACT_RESTART;
    default: return 0;
    }
}
