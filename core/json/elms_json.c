#include "elms_json.h"

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------------- writer ---------------- */

static void put(elms_jw_t *w, const char *s, size_t n)
{
    if (w->overflow)
        return;
    if (w->len + n + 1 > w->cap) {
        w->overflow = 1;
        return;
    }
    memcpy(w->buf + w->len, s, n);
    w->len += n;
}

static void put_c(elms_jw_t *w, char c)
{
    put(w, &c, 1);
}

static void put_str(elms_jw_t *w, const char *s)
{
    put_c(w, '"');
    for (; *s != '\0'; s++) {
        unsigned char c = (unsigned char)*s;
        char tmp[8];

        switch (c) {
        case '"':  put(w, "\\\"", 2); break;
        case '\\': put(w, "\\\\", 2); break;
        case '\n': put(w, "\\n", 2);  break;
        case '\r': put(w, "\\r", 2);  break;
        case '\t': put(w, "\\t", 2);  break;
        default:
            if (c < 0x20) {
                snprintf(tmp, sizeof(tmp), "\\u%04x", c);
                put(w, tmp, 6);
            } else {
                put_c(w, (c >= 0x7F) ? '?' : (char)c);
            }
        }
    }
    put_c(w, '"');
}

static void before_value(elms_jw_t *w)
{
    if (w->after_key) {
        w->after_key = 0;
        return;
    }
    if (w->need_comma[w->depth])
        put_c(w, ',');
    w->need_comma[w->depth] = 1;
}

void elms_jw_init(elms_jw_t *w, char *buf, size_t cap)
{
    memset(w, 0, sizeof(*w));
    w->buf = buf;
    w->cap = cap;
    if (buf == NULL || cap < 2)
        w->overflow = 1;
    else
        buf[0] = '\0';
}

size_t elms_jw_room(const elms_jw_t *w)
{
    if (w->overflow || w->len + 1 >= w->cap)
        return 0;
    return w->cap - w->len - 1;
}

static void begin(elms_jw_t *w, char open)
{
    before_value(w);
    put_c(w, open);
    if (w->depth >= ELMS_JW_MAX_DEPTH) {
        w->overflow = 1;
        return;
    }
    w->depth++;
    w->need_comma[w->depth] = 0;
}

static void end(elms_jw_t *w, char close)
{
    if (w->depth == 0 || w->after_key) {
        w->overflow = 1;
        return;
    }
    put_c(w, close);
    w->depth--;
}

void elms_jw_obj_begin(elms_jw_t *w) { begin(w, '{'); }
void elms_jw_obj_end(elms_jw_t *w)   { end(w, '}'); }
void elms_jw_arr_begin(elms_jw_t *w) { begin(w, '['); }
void elms_jw_arr_end(elms_jw_t *w)   { end(w, ']'); }

void elms_jw_key(elms_jw_t *w, const char *key)
{
    if (w->need_comma[w->depth])
        put_c(w, ',');
    w->need_comma[w->depth] = 1;
    put_str(w, key);
    put_c(w, ':');
    w->after_key = 1;
}

void elms_jw_str(elms_jw_t *w, const char *s)
{
    before_value(w);
    if (s == NULL)
        put(w, "null", 4);
    else
        put_str(w, s);
}

void elms_jw_int(elms_jw_t *w, long long v)
{
    char tmp[32];
    before_value(w);
    int n = snprintf(tmp, sizeof(tmp), "%lld", v);
    put(w, tmp, (size_t)n);
}

void elms_jw_uint(elms_jw_t *w, unsigned long long v)
{
    char tmp[32];
    before_value(w);
    int n = snprintf(tmp, sizeof(tmp), "%llu", v);
    put(w, tmp, (size_t)n);
}

void elms_jw_dbl(elms_jw_t *w, double v, int decimals)
{
    char tmp[64];
    before_value(w);
    if (!isfinite(v)) {
        put(w, "null", 4);
        return;
    }
    if (decimals < 0)
        decimals = 0;
    if (decimals > 6)
        decimals = 6;
    int n = snprintf(tmp, sizeof(tmp), "%.*f", decimals, v);
    if (n < 0 || (size_t)n >= sizeof(tmp))
        put(w, "null", 4);
    else
        put(w, tmp, (size_t)n);
}

void elms_jw_bool(elms_jw_t *w, int v)
{
    before_value(w);
    put(w, v ? "true" : "false", v ? 4 : 5);
}

void elms_jw_null(elms_jw_t *w)
{
    before_value(w);
    put(w, "null", 4);
}

void elms_jw_kstr(elms_jw_t *w, const char *k, const char *v)   { elms_jw_key(w, k); elms_jw_str(w, v); }
void elms_jw_kint(elms_jw_t *w, const char *k, long long v)     { elms_jw_key(w, k); elms_jw_int(w, v); }
void elms_jw_kuint(elms_jw_t *w, const char *k, unsigned long long v) { elms_jw_key(w, k); elms_jw_uint(w, v); }
void elms_jw_kdbl(elms_jw_t *w, const char *k, double v, int d) { elms_jw_key(w, k); elms_jw_dbl(w, v, d); }
void elms_jw_kbool(elms_jw_t *w, const char *k, int v)          { elms_jw_key(w, k); elms_jw_bool(w, v); }

int elms_jw_finish(elms_jw_t *w)
{
    if (w->overflow || w->depth != 0 || w->after_key)
        return -1;
    w->buf[w->len] = '\0';
    return (int)w->len;
}

/* ---------------- parser ---------------- */

typedef struct {
    const char  *s;
    int          len, pos;
    elms_jtok_t *t;
    int          max, n;
} jp_t;

static void skip_ws(jp_t *p)
{
    while (p->pos < p->len) {
        char c = p->s[p->pos];
        if (c != ' ' && c != '\t' && c != '\n' && c != '\r')
            break;
        p->pos++;
    }
}

static int new_tok(jp_t *p, int type, int start)
{
    if (p->n >= p->max)
        return ELMS_JSON_E_TOKENS;
    elms_jtok_t *k = &p->t[p->n];
    k->type  = (uint8_t)type;
    k->start = start;
    k->end   = start;
    k->size  = 0;
    k->next  = p->n + 1;
    return p->n++;
}

static int is_digit(char c) { return c >= '0' && c <= '9'; }

static int hexv(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int parse_string(jp_t *p)
{
    int start = ++p->pos;                       /* skip the opening quote */

    for (;;) {
        if (p->pos >= p->len)
            return ELMS_JSON_E_SYNTAX;
        char c = p->s[p->pos];
        if (c == '"')
            break;
        if ((unsigned char)c < 0x20)
            return ELMS_JSON_E_SYNTAX;
        if (c == '\\') {
            p->pos++;
            if (p->pos >= p->len)
                return ELMS_JSON_E_SYNTAX;
            char e = p->s[p->pos];
            if (e == 'u') {
                for (int i = 1; i <= 4; i++)
                    if (p->pos + i >= p->len || hexv(p->s[p->pos + i]) < 0)
                        return ELMS_JSON_E_SYNTAX;
                p->pos += 4;
            } else if (strchr("\"\\/bfnrt", e) == NULL || e == '\0') {
                return ELMS_JSON_E_SYNTAX;
            }
        }
        p->pos++;
    }

    int idx = new_tok(p, ELMS_JT_STR, start);
    if (idx < 0)
        return idx;
    p->t[idx].end = p->pos;
    p->pos++;                                   /* skip the closing quote */
    return idx;
}

static int parse_number(jp_t *p)
{
    int start = p->pos;

    if (p->s[p->pos] == '-')
        p->pos++;
    if (p->pos >= p->len)
        return ELMS_JSON_E_SYNTAX;
    if (p->s[p->pos] == '0') {
        p->pos++;
    } else if (p->s[p->pos] >= '1' && p->s[p->pos] <= '9') {
        while (p->pos < p->len && is_digit(p->s[p->pos]))
            p->pos++;
    } else {
        return ELMS_JSON_E_SYNTAX;
    }
    if (p->pos < p->len && p->s[p->pos] == '.') {
        p->pos++;
        if (p->pos >= p->len || !is_digit(p->s[p->pos]))
            return ELMS_JSON_E_SYNTAX;
        while (p->pos < p->len && is_digit(p->s[p->pos]))
            p->pos++;
    }
    if (p->pos < p->len && (p->s[p->pos] == 'e' || p->s[p->pos] == 'E')) {
        p->pos++;
        if (p->pos < p->len && (p->s[p->pos] == '+' || p->s[p->pos] == '-'))
            p->pos++;
        if (p->pos >= p->len || !is_digit(p->s[p->pos]))
            return ELMS_JSON_E_SYNTAX;
        while (p->pos < p->len && is_digit(p->s[p->pos]))
            p->pos++;
    }

    int idx = new_tok(p, ELMS_JT_NUM, start);
    if (idx >= 0)
        p->t[idx].end = p->pos;
    return idx;
}

static int parse_literal(jp_t *p, const char *word, int type)
{
    int n = (int)strlen(word);

    if (p->pos + n > p->len || memcmp(p->s + p->pos, word, (size_t)n) != 0)
        return ELMS_JSON_E_SYNTAX;
    int idx = new_tok(p, type, p->pos);
    if (idx >= 0) {
        p->pos += n;
        p->t[idx].end = p->pos;
    }
    return idx;
}

static int parse_value(jp_t *p, int depth)
{
    skip_ws(p);
    if (p->pos >= p->len)
        return ELMS_JSON_E_SYNTAX;
    char c = p->s[p->pos];

    if (c == '{' || c == '[') {
        int is_obj = (c == '{');
        char close = is_obj ? '}' : ']';

        if (depth >= ELMS_JSON_MAX_DEPTH)
            return ELMS_JSON_E_DEPTH;
        int idx = new_tok(p, is_obj ? ELMS_JT_OBJ : ELMS_JT_ARR, p->pos);
        if (idx < 0)
            return idx;
        p->pos++;

        int count = 0;
        skip_ws(p);
        if (p->pos < p->len && p->s[p->pos] == close) {
            p->pos++;
        } else {
            for (;;) {
                int r;

                if (is_obj) {
                    skip_ws(p);
                    if (p->pos >= p->len || p->s[p->pos] != '"')
                        return ELMS_JSON_E_SYNTAX;
                    r = parse_string(p);
                    if (r < 0)
                        return r;
                    skip_ws(p);
                    if (p->pos >= p->len || p->s[p->pos] != ':')
                        return ELMS_JSON_E_SYNTAX;
                    p->pos++;
                }
                r = parse_value(p, depth + 1);
                if (r < 0)
                    return r;
                count++;

                skip_ws(p);
                if (p->pos >= p->len)
                    return ELMS_JSON_E_SYNTAX;
                if (p->s[p->pos] == ',') {
                    p->pos++;
                    continue;
                }
                if (p->s[p->pos] == close) {
                    p->pos++;
                    break;
                }
                return ELMS_JSON_E_SYNTAX;
            }
        }
        p->t[idx].size = count;
        p->t[idx].end  = p->pos;
        p->t[idx].next = p->n;
        return idx;
    }

    if (c == '"')
        return parse_string(p);
    if (c == '-' || is_digit(c))
        return parse_number(p);
    if (c == 't')
        return parse_literal(p, "true", ELMS_JT_BOOL);
    if (c == 'f')
        return parse_literal(p, "false", ELMS_JT_BOOL);
    if (c == 'n')
        return parse_literal(p, "null", ELMS_JT_NULL);
    return ELMS_JSON_E_SYNTAX;
}

int elms_json_parse(const char *s, size_t len, elms_jtok_t *toks, int max_toks)
{
    if (s == NULL || toks == NULL || max_toks < 1)
        return ELMS_JSON_E_ARG;
    if (len > ELMS_JSON_MAX_LEN)
        return ELMS_JSON_E_TOOBIG;

    jp_t p = { s, (int)len, 0, toks, max_toks, 0 };
    int r = parse_value(&p, 0);
    if (r < 0)
        return r;
    skip_ws(&p);
    if (p.pos != p.len)
        return ELMS_JSON_E_SYNTAX;
    return p.n;
}

int elms_json_get(const char *s, const elms_jtok_t *t, int obj, const char *key)
{
    if (obj < 0 || t[obj].type != ELMS_JT_OBJ)
        return -1;

    size_t klen = strlen(key);
    int j = obj + 1;

    for (int i = 0; i < t[obj].size; i++) {
        const elms_jtok_t *k = &t[j];
        if ((size_t)(k->end - k->start) == klen && memcmp(s + k->start, key, klen) == 0)
            return j + 1;
        j = t[j + 1].next;
    }
    return -1;
}

int elms_json_str(const char *s, const elms_jtok_t *t, int tok, char *out, size_t cap)
{
    if (tok < 0 || out == NULL || cap == 0 || t[tok].type != ELMS_JT_STR)
        return -1;

    size_t o = 0;
    int i = t[tok].start, end = t[tok].end;

    while (i < end) {
        unsigned cp;

        if (s[i] != '\\') {
            if (o + 2 > cap)
                return -1;
            out[o++] = s[i++];
            continue;
        }
        if (++i >= end)
            return -1;
        switch (s[i]) {
        case '"':  cp = '"';  break;
        case '\\': cp = '\\'; break;
        case '/':  cp = '/';  break;
        case 'b':  cp = '\b'; break;
        case 'f':  cp = '\f'; break;
        case 'n':  cp = '\n'; break;
        case 'r':  cp = '\r'; break;
        case 't':  cp = '\t'; break;
        case 'u':
            if (i + 4 >= end)
                return -1;
            cp = 0;
            for (int k = 1; k <= 4; k++) {
                int h = hexv(s[i + k]);
                if (h < 0)
                    return -1;
                cp = cp * 16 + (unsigned)h;
            }
            i += 4;
            break;
        default:
            return -1;
        }
        i++;

        if (cp == 0)
            return -1;                          /* an embedded NUL would truncate */
        if (cp >= 0xD800 && cp <= 0xDFFF)
            cp = '?';
        if (cp < 0x80) {
            if (o + 2 > cap) return -1;
            out[o++] = (char)cp;
        } else if (cp < 0x800) {
            if (o + 3 > cap) return -1;
            out[o++] = (char)(0xC0 | (cp >> 6));
            out[o++] = (char)(0x80 | (cp & 0x3F));
        } else {
            if (o + 4 > cap) return -1;
            out[o++] = (char)(0xE0 | (cp >> 12));
            out[o++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            out[o++] = (char)(0x80 | (cp & 0x3F));
        }
    }
    out[o] = '\0';
    return 0;
}

int elms_json_int(const char *s, const elms_jtok_t *t, int tok, long long *out)
{
    char tmp[32], *e;

    if (tok < 0 || t[tok].type != ELMS_JT_NUM)
        return -1;
    int n = t[tok].end - t[tok].start;
    if (n <= 0 || n > 31)
        return -1;
    memcpy(tmp, s + t[tok].start, (size_t)n);
    tmp[n] = '\0';
    if (strpbrk(tmp, ".eE") != NULL)
        return -1;                              /* must be written as an integer */

    errno = 0;
    long long v = strtoll(tmp, &e, 10);
    if (errno != 0 || *e != '\0')
        return -1;
    *out = v;
    return 0;
}

int elms_json_dbl(const char *s, const elms_jtok_t *t, int tok, double *out)
{
    char tmp[64], *e;

    if (tok < 0 || t[tok].type != ELMS_JT_NUM)
        return -1;
    int n = t[tok].end - t[tok].start;
    if (n <= 0 || n > 63)
        return -1;
    memcpy(tmp, s + t[tok].start, (size_t)n);
    tmp[n] = '\0';

    errno = 0;
    double v = strtod(tmp, &e);
    if (errno != 0 || *e != '\0' || !isfinite(v))
        return -1;
    *out = v;
    return 0;
}

int elms_json_bool(const char *s, const elms_jtok_t *t, int tok, int *out)
{
    if (tok < 0 || t[tok].type != ELMS_JT_BOOL)
        return -1;
    *out = (s[t[tok].start] == 't');
    return 0;
}
