#ifndef ELMS_ROLES_H
#define ELMS_ROLES_H
#include <stddef.h>
#include <stdint.h>

typedef enum { ELMS_ROLE_NONE = 0, ELMS_ROLE_VIEWER = 1, ELMS_ROLE_OPERATOR = 2, ELMS_ROLE_ADMIN = 3 } elms_role_t;
#define ELMS_TOKENS_MAX     16
#define ELMS_TOKEN_NAME_MAX 32

typedef struct { elms_role_t role; char name[ELMS_TOKEN_NAME_MAX + 1]; uint8_t token[32]; } elms_token_t;
typedef struct { elms_token_t e[ELMS_TOKENS_MAX]; int n; } elms_tokens_t;

enum { ELMS_T_SERVICE_ACTION = 8, ELMS_T_RUN_DIAG = 16, ELMS_T_MAX = 16 };
enum { ELMS_ACT_START = 0, ELMS_ACT_STOP = 1, ELMS_ACT_RESTART = 2 };

int  elms_tokens_parse(const char *text, elms_tokens_t *out, char *err, size_t errlen);
int  elms_tokens_load(const char *path, elms_tokens_t *out, char *err, size_t errlen);
int  elms_tokens_legacy(const char *hex64, elms_tokens_t *out);
int  elms_tokens_match(const elms_tokens_t *t, const uint8_t token[32]);
void elms_tokens_reconcile(const elms_tokens_t *old_t, const elms_tokens_t *new_t, int map[ELMS_TOKENS_MAX]);
int  elms_hex_decode(const char *hex, size_t hexlen, uint8_t *out);
int  elms_role_can(elms_role_t role, int msg_type);
int  elms_role_can_action(elms_role_t role, int action);
const char *elms_role_name(elms_role_t role);
int  elms_role_from_name(const char *s, elms_role_t *out);
#endif
