#ifndef ELMS_SERVICE_H
#define ELMS_SERVICE_H

#include <stddef.h>

#define ELMS_SVC_OK       0
#define ELMS_SVC_ERR     (-1)
#define ELMS_SVC_DENIED  (-2)

#define ELMS_SVC_ALLOW_START    0x1u
#define ELMS_SVC_ALLOW_STOP     0x2u
#define ELMS_SVC_ALLOW_RESTART  0x4u

typedef struct {
    const char *name;          /* exact unit name, e.g. "nginx.service" */
    unsigned    allowed;       /* OR of ELMS_SVC_ALLOW_*; 0 = status only */
} elms_svc_rule_t;

typedef enum {
    ELMS_SVC_UNKNOWN = 0,
    ELMS_SVC_ACTIVE,
    ELMS_SVC_INACTIVE,
    ELMS_SVC_FAILED,
    ELMS_SVC_ACTIVATING,
    ELMS_SVC_DEACTIVATING
} elms_svc_state_t;

typedef enum {
    ELMS_SVC_START,
    ELMS_SVC_STOP,
    ELMS_SVC_RESTART
} elms_svc_action_t;

/* The rule array must outlive its use. Returns 0, or -1 on bad arguments. */
int elms_svc_init(const elms_svc_rule_t *rules, size_t count);

/* ELMS_SVC_OK, ELMS_SVC_ERR or ELMS_SVC_DENIED. */
int elms_svc_status(const char *name, elms_svc_state_t *out);
int elms_svc_action(const char *name, elms_svc_action_t act);

const char *elms_svc_state_str(elms_svc_state_t s);

#endif /* ELMS_SERVICE_H */