#ifndef ELMS_AGENT_H
#define ELMS_AGENT_H

#include "elms_config.h"
#include "elms_loop.h"

#define ELMS_AGENT_VERSION "0.1.0"

typedef struct elms_agent elms_agent_t;

/* Registers everything (listener, sampling timer, Netlink) on 'loop'. */
elms_agent_t *elms_agent_create(elms_loop_t *loop, const elms_config_t *cfg);
void elms_agent_destroy(elms_agent_t *a);
void elms_agent_reopen_audit(elms_agent_t *a);
int  elms_agent_reload(elms_agent_t *a, const char *cfg_path);
int  elms_agent_port(const elms_agent_t *a);
/* Adds a log entry and broadcasts it as an EVENT. */
void elms_agent_log(elms_agent_t *a, const char *severity, const char *source,
                    const char *fmt, ...) __attribute__((format(printf, 4, 5)));

#endif /* ELMS_AGENT_H */
