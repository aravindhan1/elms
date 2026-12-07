#ifndef ELMS_AUDIT_H
#define ELMS_AUDIT_H

typedef struct elms_audit elms_audit_t;

elms_audit_t *elms_audit_open(const char *path);
void          elms_audit_close(elms_audit_t *au);
int           elms_audit_write(elms_audit_t *au, int sync, const char *peer,
                               const char *client, const char *event,
                               const char *detail, const char *result);

#endif
