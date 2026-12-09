#ifndef ELMS_AUTH_H
#define ELMS_AUTH_H

#include <stddef.h>

#define ELMS_AUTH_MAX_TOKEN 128

int elms_auth_verify_token(const char *expected, const char *provided);
int elms_auth_gen_token(char *out, size_t out_cap, size_t random_bytes);

#endif
