#include "elms_req.h"
#include <string.h>
#include "elms_json.h"

#define NTOK 16

static int open_obj(const char *json, size_t n, elms_jtok_t *tk, const char **why)
{
    int r = elms_json_parse(json, n, tk, NTOK);

    if (r < 1 || tk[0].type != ELMS_JT_OBJ) {
        *why = "payload must be a JSON object";
        return -1;
    }
    return 0;
}

/* 0 = ok (*present tells whether the key exists), -1 = wrong type or out of range. */
static int get_int(const char *s, const elms_jtok_t *tk, const char *key,
                   long long lo, long long hi, long long *out, int *present)
{
    long long x;
    int v = elms_json_get(s, tk, 0, key);

    *present = (v >= 0);
    if (v < 0)
        return 0;
    if (elms_json_int(s, tk, v, &x) != 0 || x < lo || x > hi)
        return -1;
    *out = x;
    return 0;
}

int elms_req_hist(const char *json, size_t n, elms_req_hist_t *out, const char **why)
{
    elms_jtok_t tk[NTOK];
    char name[8];
    long long x = 0;
    int v, pr;

    if (json == NULL || out == NULL || why == NULL)
        return -1;
    if (n == 0) {
        *why = "need {\"metric\":\"cpu\",\"last_s\":3600}";
        return -1;
    }
    if (open_obj(json, n, tk, why) != 0)
        return -1;
    v = elms_json_get(json, tk, 0, "metric");
    if (v < 0 || elms_json_str(json, tk, v, name, sizeof(name)) != 0 ||
        elms_hist_metric_from_name(name, &out->metric) != 0) {
        *why = "metric must be cpu, mem, temp, load, disk, rx or tx";
        return -1;
    }
    if (get_int(json, tk, "last_s", 10, 86400, &x, &pr) != 0 || !pr) {
        *why = "last_s must be an integer 10..86400";
        return -1;
    }
    out->last_s = (uint32_t)x;
    out->max_points = 120;
    if (get_int(json, tk, "max_points", 10, 600, &x, &pr) != 0) {
        *why = "max_points must be an integer 10..600";
        return -1;
    }
    if (pr)
        out->max_points = (int)x;
    return 0;
}

int elms_req_faults(const char *json, size_t n, elms_req_faults_t *out, const char **why)
{
    elms_jtok_t tk[NTOK];
    long long x = 0;
    int v, pr;

    if (json == NULL || out == NULL || why == NULL)
        return -1;
    out->active = 1;
    out->since_id = 0;
    out->limit = 50;
    if (n == 0)
        return 0;
    if (open_obj(json, n, tk, why) != 0)
        return -1;
    v = elms_json_get(json, tk, 0, "active");
    if (v >= 0 && elms_json_bool(json, tk, v, &out->active) != 0) {
        *why = "active must be true or false";
        return -1;
    }
    out->active = out->active ? 1 : 0;
    if (get_int(json, tk, "since_id", 0, 4294967295LL, &x, &pr) != 0) {
        *why = "since_id must be an integer >= 0";
        return -1;
    }
    if (pr)
        out->since_id = (uint32_t)x;
    if (get_int(json, tk, "limit", 1, 100, &x, &pr) != 0) {
        *why = "limit must be an integer 1..100";
        return -1;
    }
    if (pr)
        out->limit = (int)x;
    return 0;
}

int elms_req_diag(const char *json, size_t n, char name[33], const char **why)
{
    elms_jtok_t tk[NTOK];
    int v;

    if (json == NULL || name == NULL || why == NULL)
        return -1;
    if (n == 0) {
        *why = "need {\"name\":\"df\"}";
        return -1;
    }
    if (open_obj(json, n, tk, why) != 0)
        return -1;
    v = elms_json_get(json, tk, 0, "name");
    if (v < 0 || elms_json_str(json, tk, v, name, 33) != 0 || name[0] == '\0') {
        *why = "name must be a string of 1 to 32 characters";
        return -1;
    }
    return 0;
}
