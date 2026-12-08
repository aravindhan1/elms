#define _GNU_SOURCE
#include "t.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "elms_fault.h"

static int hooks; static char lastev[16];
static void hk(const elms_fault_t *f, const char *ev, void *a) { (void)f; (void)a; hooks++; snprintf(lastev, sizeof lastev, "%s", ev); }

int main(void)
{
    elms_faults_t *f = elms_faults_create(NULL, 0, hk, NULL);
    CHECK(elms_fault_raise(f, "cpu:", 1, "hot", 100) == 0 && hooks == 1 && !strcmp(lastev, "open"));
    CHECK(elms_fault_raise(f, "cpu:", 1, "hot", 101) == 0 && hooks == 1);
    CHECK(elms_fault_raise(f, "cpu:", 3, "hotter", 102) == 0 && hooks == 2 && !strcmp(lastev, "escalate"));
    elms_fault_t o[4];
    CHECK(elms_faults_list(f, 1, 0, 10, o, 4) == 1 && o[0].count == 3 && o[0].sev == 3 && o[0].state == ELMS_FS_NOTIFIED);
    CHECK(elms_fault_failed(f, "cpu:", "x", 103) == -1);
    CHECK(elms_fault_recovering(f, "cpu:", "r", 104) == 0 && elms_fault_recovering(f, "cpu:", "r", 104) == 1);
    CHECK(elms_fault_raise(f, "cpu:", 1, "again", 105) == 0);
    elms_faults_list(f, 1, 0, 10, o, 4); CHECK(o[0].state == ELMS_FS_RECOVERING && o[0].count == 4);
    CHECK(elms_fault_failed(f, "cpu:", "gave up", 106) == 0 && elms_fault_failed(f, "cpu:", "", 106) == 1);
    CHECK(elms_fault_recovering(f, "cpu:", "slid", 107) == 0);
    CHECK(elms_fault_resolve(f, "cpu:", "ok", 108) == 0 && elms_fault_resolve(f, "cpu:", "ok", 109) == 1);
    CHECK(elms_fault_recovering(f, "cpu:", "", 110) == -1 && elms_fault_failed(f, "cpu:", "", 110) == -1);
    CHECK(elms_fault_raise(f, "cpu:", 1, "new", 111) == 0);
    elms_faults_list(f, 0, 0, 10, o, 4);
    CHECK(o[0].id == 1 && o[0].state == ELMS_FS_RESOLVED && o[1].id == 2 && o[1].state == ELMS_FS_NOTIFIED);
    CHECK(elms_faults_last_id(f) == 2);
    int worst; CHECK(elms_faults_active(f, &worst) == 1 && worst == 1);
    CHECK(elms_faults_list(f, 0, 1, 10, o, 4) == 1 && o[0].id == 2);
    CHECK(elms_fault_raise(f, "bad key", 1, "", 1) == -1 && elms_fault_raise(f, "k", 9, "", 1) == -1);
    char longk[80]; memset(longk, 'a', 79); longk[79] = 0; CHECK(elms_fault_raise(f, longk, 1, "", 1) == -1);
    for (int i = 0; i < 40; i++) { char k[32]; snprintf(k, sizeof k, "svc:u%d", i); int r = elms_fault_raise(f, k, 1, "", 200); if (i < 31) CHECK(r == 0); else CHECK(r == -2); }
    elms_faults_destroy(f);

    char dir[] = "/tmp/elms_fXXXXXX"; CHECK(mkdtemp(dir) != NULL);
    char path[128]; snprintf(path, sizeof path, "%s/faults.jsonl", dir);
    f = elms_faults_create(path, 16, NULL, NULL);
    CHECK(elms_faults_load(f, 1000) == 0);
    elms_fault_raise(f, "svc:cron.service", 2, "say \"hi\" \\ end", 1001);
    elms_fault_raise(f, "disk:/", 3, "full", 1002);
    elms_fault_resolve(f, "disk:/", "ok", 1003);
    elms_faults_destroy(f);
    FILE *a = fopen(path, "a"); fputs("{garbage\n{\"seq\":9,\"ts\":1,\"id\":1,\"key\":\"x\"\n", a); fputs("{\"seq\":9", a); fclose(a);
    f = elms_faults_create(path, 16, NULL, NULL);
    CHECK(elms_faults_load(f, 2000) == 3);
    CHECK(elms_faults_last_id(f) == 2);
    CHECK(elms_faults_active(f, NULL) == 0);
    elms_faults_list(f, 0, 0, 10, o, 4);
    CHECK(o[0].id == 1 && o[0].state == ELMS_FS_RESOLVED && !strcmp(o[0].detail, "agent-restart") && o[0].resolved_ts == 2000);
    CHECK(o[1].id == 2 && !strcmp(o[1].key, "disk:/"));
    CHECK(elms_fault_raise(f, "net:eth0", 1, "", 2001) == 0 && elms_faults_last_id(f) == 3);
    elms_faults_destroy(f);

    char p2[128]; snprintf(p2, sizeof p2, "%s/r.jsonl", dir);
    f = elms_faults_create(p2, 16, NULL, NULL); elms_faults_load(f, 1);
    elms_fault_raise(f, "keep:me", 2, "stays open", 10);
    for (int i = 0; i < 400; i++) { elms_fault_raise(f, "flap:x", 1, "flapping with a rather long detail text to fill the file", (uint32_t)(20 + i)); elms_fault_resolve(f, "flap:x", "up", (uint32_t)(20 + i)); }
    elms_faults_destroy(f);
    char old[140]; snprintf(old, sizeof old, "%s.1", p2);
    CHECK(access(old, F_OK) == 0);
    f = elms_faults_create(p2, 16, NULL, NULL); elms_faults_load(f, 9999);
    CHECK(elms_faults_last_id(f) >= 100);
    elms_faults_destroy(f);

    f = elms_faults_create("/proc/nope/faults.jsonl", 16, NULL, NULL);
    CHECK(elms_fault_raise(f, "a:b", 1, "", 1) == 0 && elms_faults_persist_errors(f) >= 1);
    elms_faults_destroy(f);
    char cmd[200]; snprintf(cmd, sizeof cmd, "rm -rf %s", dir); CHECK(system(cmd) == 0);
    T_DONE("test_fault");
}
