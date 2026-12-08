#include "elms_recovery.h"
#include <stdlib.h>
#include <string.h>

#define MAXU 8
#define MAXA 20

struct unit { char name[64]; long long at[MAXA]; int n; long long healthy_since; };
struct elms_rec { elms_rec_cfg_t cfg; struct unit u[MAXU]; int n; };

elms_rec_t *elms_rec_create(const elms_rec_cfg_t *cfg, const char *const *units, int n)
{
    if (!cfg || n < 0 || n > MAXU || cfg->max_restarts < 1 || cfg->max_restarts > MAXA) return NULL;
    elms_rec_t *r = calloc(1, sizeof *r);
    if (!r) return NULL;
    r->cfg = *cfg;
    for (int i = 0; i < n; i++) {
        if (!units[i] || strlen(units[i]) >= sizeof r->u[i].name) { free(r); return NULL; }
        strcpy(r->u[i].name, units[i]);
    }
    r->n = n;
    return r;
}

void elms_rec_destroy(elms_rec_t *r) { free(r); }

static struct unit *find(elms_rec_t *r, const char *name)
{
    if (!r || !name) return NULL;
    for (int i = 0; i < r->n; i++) if (!strcmp(r->u[i].name, name)) return &r->u[i];
    return NULL;
}

static void prune(elms_rec_t *r, struct unit *u, long long now)
{
    long long win = (long long)r->cfg.window_s * 1000, keep = 0;
    for (int i = 0; i < u->n; i++)
        if (now - u->at[i] < win) u->at[keep++] = u->at[i];
    u->n = (int)keep;
}

elms_rec_decision_t elms_rec_on_failure(elms_rec_t *r, const char *unit, long long now)
{
    elms_rec_decision_t d = { ELMS_REC_IGNORE, 0, 0 };
    struct unit *u = find(r, unit);
    if (!u) return d;
    u->healthy_since = 0;
    prune(r, u, now);
    if (u->n >= r->cfg.max_restarts) { d.action = ELMS_REC_GIVE_UP; d.attempt = u->n; return d; }
    long long delay = r->cfg.backoff_ms;
    for (int i = 0; i < u->n && delay < r->cfg.backoff_max_ms; i++) delay *= 2;
    if (delay > r->cfg.backoff_max_ms) delay = r->cfg.backoff_max_ms;
    d.action = ELMS_REC_RESTART_AT; d.at_ms = now + delay; d.attempt = u->n + 1;
    return d;
}

void elms_rec_on_attempt(elms_rec_t *r, const char *unit, long long now)
{
    struct unit *u = find(r, unit);
    if (!u) return;
    if (u->n >= MAXA) { memmove(u->at, u->at + 1, (MAXA - 1) * sizeof u->at[0]); u->n = MAXA - 1; }
    u->at[u->n++] = now;
}

void elms_rec_on_healthy(elms_rec_t *r, const char *unit, long long now)
{
    struct unit *u = find(r, unit);
    if (!u) return;
    if (u->healthy_since == 0) u->healthy_since = now ? now : 1;
    else if (now - u->healthy_since >= (long long)r->cfg.stable_s * 1000) u->n = 0;
}
