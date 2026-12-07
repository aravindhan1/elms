#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "elms_audit.h"

static int g_run, g_fail;
#define CHECK(c) do { g_run++; if (!(c)) { g_fail++; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

int main(void)
{
    char path[64], rot[64];
    int p = (int)getpid();
    snprintf(path, sizeof(path), "/tmp/elms_audit_%d.jsonl", p);
    snprintf(rot, sizeof(rot), "/tmp/elms_audit_%d.jsonl.1", p);
    unlink(path);
    unlink(rot);

    elms_audit_t *au = elms_audit_open(path);
    CHECK(au != NULL);
    CHECK(elms_audit_write(au, 1, "10.0.0.2:1234", "evil\"client\nline", "auth", "token \"bad\"\n", "denied") == 0);

    /* Simulate logrotate rename + SIGHUP reopen */
    CHECK(rename(path, rot) == 0);
    CHECK(elms_audit_reopen(au) == 0);
    CHECK(elms_audit_write(au, 1, "10.0.0.2:1234", "cli", "service_action", "restart cron.service", "active") == 0);
    elms_audit_close(au);

    /* Fail-closed check: NULL audit handle returns error */
    CHECK(elms_audit_write(NULL, 1, "p", "c", "e", "d", "r") != 0);

    FILE *f1 = fopen(rot, "r");
    FILE *f2 = fopen(path, "r");
    CHECK(f1 != NULL && f2 != NULL);
    char l1[512] = {0}, l2[512] = {0};
    CHECK(fgets(l1, sizeof(l1), f1) != NULL);
    CHECK(fgets(l2, sizeof(l2), f2) != NULL);
    fclose(f1);
    fclose(f2);
    unlink(path);
    unlink(rot);

    /* Escaped quotes and newlines must stay on a single valid JSONL line */
    CHECK(strstr(l1, "evil\\\"client\\nline") != NULL);
    CHECK(strstr(l2, "\"result\":\"active\"") != NULL);

    printf("%d checks, %d failed\n", g_run, g_fail);
    return g_fail != 0;
}
