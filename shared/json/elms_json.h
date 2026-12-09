#ifndef ELMS_JSON_H
#define ELMS_JSON_H

#include <stddef.h>
#include <stdint.h>

/* ===== writer: builds JSON in a caller buffer and never writes past it ===== */
#define ELMS_JW_MAX_DEPTH 12

typedef struct {
    char    *buf;
    size_t   cap, len;
    int      overflow;          /* set once anything did not fit or was misused */
    int      depth, after_key;
    uint8_t  need_comma[ELMS_JW_MAX_DEPTH + 1];
} elms_jw_t;

void   elms_jw_init(elms_jw_t *w, char *buf, size_t cap);
size_t elms_jw_room(const elms_jw_t *w);
void elms_jw_obj_begin(elms_jw_t *w);
void elms_jw_obj_end(elms_jw_t *w);
void elms_jw_arr_begin(elms_jw_t *w);
void elms_jw_arr_end(elms_jw_t *w);
void elms_jw_key(elms_jw_t *w, const char *key);
void elms_jw_str(elms_jw_t *w, const char *s);     /* ASCII only: bytes >= 0x7F become '?' */
void elms_jw_int(elms_jw_t *w, long long v);
void elms_jw_uint(elms_jw_t *w, unsigned long long v);
void elms_jw_dbl(elms_jw_t *w, double v, int decimals);   /* NaN / inf -> null */
void elms_jw_bool(elms_jw_t *w, int v);
void elms_jw_null(elms_jw_t *w);
void elms_jw_kstr(elms_jw_t *w, const char *k, const char *v);
void elms_jw_kint(elms_jw_t *w, const char *k, long long v);
void elms_jw_kuint(elms_jw_t *w, const char *k, unsigned long long v);
void elms_jw_kdbl(elms_jw_t *w, const char *k, double v, int decimals);
void elms_jw_kbool(elms_jw_t *w, const char *k, int v);
/* Length of the NUL-terminated text, or -1 if it overflowed or is unbalanced. */
int  elms_jw_finish(elms_jw_t *w);

/* ===== parser: strict, bounded, no allocation ===== */
#define ELMS_JSON_MAX_DEPTH 8
#define ELMS_JSON_MAX_LEN   (1024 * 1024)
#define ELMS_JSON_E_SYNTAX (-1)
#define ELMS_JSON_E_DEPTH  (-2)
#define ELMS_JSON_E_TOKENS (-3)
#define ELMS_JSON_E_TOOBIG (-4)
#define ELMS_JSON_E_ARG    (-5)

typedef enum { ELMS_JT_OBJ = 1, ELMS_JT_ARR, ELMS_JT_STR, ELMS_JT_NUM,
               ELMS_JT_BOOL, ELMS_JT_NULL } elms_jtype_t;

typedef struct {
    uint8_t type;
    int     start, end;     /* byte range in the text (strings: without the quotes) */
    int     size;           /* OBJ: number of pairs, ARR: number of elements */
    int     next;           /* index of the first token after this subtree */
} elms_jtok_t;

/* Returns the number of tokens (the root is token 0), or a negative error. */
int elms_json_parse(const char *s, size_t len, elms_jtok_t *toks, int max_toks);
/* Token index of the value for 'key' in object token 'obj', or -1. */
int elms_json_get(const char *s, const elms_jtok_t *t, int obj, const char *key);
int elms_json_str(const char *s, const elms_jtok_t *t, int tok, char *out, size_t cap);
int elms_json_int(const char *s, const elms_jtok_t *t, int tok, long long *out);
int elms_json_dbl(const char *s, const elms_jtok_t *t, int tok, double *out);
int elms_json_bool(const char *s, const elms_jtok_t *t, int tok, int *out);

#endif /* ELMS_JSON_H */
