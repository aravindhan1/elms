#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "elms_audit.h"

static int g_run, g_fail;
#define CHECK(c) do { g_run++; if (!(c)) { g_fail++; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

int main(void)
{
    char path[64];
    snprintf(path, sizeof(path), "/tmp/elms_audit_%d.jsonl", (int)getpid());
    unlink(path);

    elms_audit_t *au = elms_audit_open(path);
    CHECK(au != NULL);
    CHECK(elms_audit_write(au, 1, "10.0.0.2:1234", "cli", "auth", "token verified", "ok") == 0);
    elms_audit_close(au);

    /* Reopen and append a second record without truncating */
    au = elms_audit_open(path);
    CHECK(au != NULL);
    CHECK(elms_audit_write(au, 0, "10.0.0.2:1234", "cli", "service_action", "restart cron.service", "ok") == 0);
    elms_audit_close(au);

    FILE *f = fopen(path, "r");
    CHECK(f != NULL);
    char l1[512] = {0}, l2[512] = {0};
    CHECK(fgets(l1, sizeof(l1), f) != NULL);
    CHECK(fgets(l2, sizeof(l2), f) != NULL);
    fclose(f);
    unlink(path);

    CHECK(strstr(l1, "\"event\":\"auth\"") != NULL);
    CHECK(strstr(l2, "\"detail\":\"restart cron.service\"") != NULL);

    printf("%d checks, %d failed\n", g_run, g_fail);
    return g_fail != 0;
}
