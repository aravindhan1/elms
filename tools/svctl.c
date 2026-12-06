#include <stdio.h>
#include <string.h>

#include "elms_service.h"

static const elms_svc_rule_t RULES[] = {
    { "elms-test.service",
      ELMS_SVC_ALLOW_START | ELMS_SVC_ALLOW_STOP | ELMS_SVC_ALLOW_RESTART },
    { "ssh.service", 0 },                   /* status only: never stop SSH */
};

static const char *result_str(int rc)
{
    if (rc == ELMS_SVC_OK)     return "ok";
    if (rc == ELMS_SVC_DENIED) return "DENIED";
    return "error";
}

int main(int argc, char *argv[])
{
    if (argc != 3) {
        fprintf(stderr, "usage: %s <status|start|stop|restart> <name>\n", argv[0]);
        return 1;
    }

    elms_svc_init(RULES, sizeof(RULES) / sizeof(RULES[0]));

    int rc;
    if (strcmp(argv[1], "status") == 0) {
        elms_svc_state_t st = ELMS_SVC_UNKNOWN;
        rc = elms_svc_status(argv[2], &st);
        if (rc == ELMS_SVC_OK)
            printf("%s: %s\n", argv[2], elms_svc_state_str(st));
        else
            printf("%s: %s\n", argv[2], result_str(rc));
        return rc == ELMS_SVC_OK ? 0 : 1;
    }

    elms_svc_action_t act;
    if      (strcmp(argv[1], "start") == 0)   act = ELMS_SVC_START;
    else if (strcmp(argv[1], "stop") == 0)    act = ELMS_SVC_STOP;
    else if (strcmp(argv[1], "restart") == 0) act = ELMS_SVC_RESTART;
    else {
        fprintf(stderr, "unknown action '%s'\n", argv[1]);
        return 1;
    }

    rc = elms_svc_action(argv[2], act);
    printf("%s %s: %s\n", argv[1], argv[2], result_str(rc));
    return rc == ELMS_SVC_OK ? 0 : 1;
}