#ifndef ELMS_RECOVERY_H
#define ELMS_RECOVERY_H
#include <stdint.h>

typedef struct { int max_restarts; uint32_t window_s, backoff_ms, backoff_max_ms, stable_s; } elms_rec_cfg_t;
typedef enum { ELMS_REC_IGNORE = 0, ELMS_REC_RESTART_AT, ELMS_REC_GIVE_UP } elms_rec_action_t;
typedef struct { elms_rec_action_t action; long long at_ms; int attempt; } elms_rec_decision_t;
typedef struct elms_rec elms_rec_t;

elms_rec_t *elms_rec_create(const elms_rec_cfg_t *cfg, const char *const *units, int n);
void elms_rec_destroy(elms_rec_t *r);
elms_rec_decision_t elms_rec_on_failure(elms_rec_t *r, const char *unit, long long now_ms);
void elms_rec_on_attempt(elms_rec_t *r, const char *unit, long long now_ms);
void elms_rec_on_healthy(elms_rec_t *r, const char *unit, long long now_ms);
#endif
