#include <stdio.h>
#include <string.h>
#include "elms_auth.h"

static int g_run, g_fail;
#define CHECK(c) do { g_run++; if (!(c)) { g_fail++; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

int main(void)
{
    char t1[65], t2[65];
    CHECK(elms_auth_gen_token(t1, sizeof(t1), 32) == 0);
    CHECK(elms_auth_gen_token(t2, sizeof(t2), 32) == 0);
    CHECK(strlen(t1) == 64);
    CHECK(strcmp(t1, t2) != 0);

    CHECK(elms_auth_verify_token(t1, t1) == 1);
    CHECK(elms_auth_verify_token(t1, t2) == 0);
    CHECK(elms_auth_verify_token(t1, "short") == 0);
    CHECK(elms_auth_verify_token("", "") == 0);
    CHECK(elms_auth_verify_token(NULL, t1) == 0);
    CHECK(elms_auth_verify_token(t1, NULL) == 0);

    printf("%d checks, %d failed\n", g_run, g_fail);
    return g_fail != 0;
}
