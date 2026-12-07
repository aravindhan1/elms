#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "elms_auth.h"
#include "elms_config.h"

static int g_run, g_fail;
#define CHECK(c) do { g_run++; if (!(c)) { g_fail++; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

int main(void)
{
    char t1[65], t2[65], over[140];
    CHECK(elms_auth_gen_token(t1, sizeof(t1), 32) == 0);
    CHECK(elms_auth_gen_token(t2, sizeof(t2), 32) == 0);
    CHECK(strlen(t1) == 64);
    CHECK(strcmp(t1, t2) != 0);

    memset(over, 'a', sizeof(over) - 1);
    over[sizeof(over) - 1] = '\0';

    CHECK(elms_auth_verify_token(t1, t1) == 1);
    CHECK(elms_auth_verify_token(t1, t2) == 0);
    CHECK(elms_auth_verify_token(t1, "") == 0);
    CHECK(elms_auth_verify_token(t1, over) == 0);
    CHECK(elms_auth_verify_token(over, over) == 0);
    CHECK(elms_auth_verify_token(NULL, t1) == 0);
    CHECK(elms_auth_verify_token(t1, NULL) == 0);

    elms_config_t cfg;
    char err[200];
    CHECK(elms_config_parse("[security]\nauth_token = short\n", &cfg, err, sizeof(err)) != 0);
    CHECK(elms_config_parse("[security]\nauth_token = REPLACE_WITH_64_HEX_TOKEN\n", &cfg, err, sizeof(err)) != 0);
    CHECK(elms_config_parse("[security]\nauth_token = 0000000000000000000000000000000000000000000000000000000000000000\n", &cfg, err, sizeof(err)) != 0);

    char valid_cfg[256];
    snprintf(valid_cfg, sizeof(valid_cfg), "[security]\nauth_token = %s\n", t1);
    CHECK(elms_config_parse(valid_cfg, &cfg, err, sizeof(err)) == 0);

    /* Non-root file must fail elms_config_check_perms */
    char tmpc[64];
    snprintf(tmpc, sizeof(tmpc), "/tmp/elms_perm_%d.conf", (int)getpid());
    FILE *f = fopen(tmpc, "w");
    CHECK(f != NULL);
    fprintf(f, "%s", valid_cfg);
    fclose(f);
    chmod(tmpc, 0640);
    if (geteuid() != 0)
        CHECK(elms_config_check_perms(tmpc, err, sizeof(err)) != 0);
    unlink(tmpc);

    printf("%d checks, %d failed\n", g_run, g_fail);
    return g_fail != 0;
}
