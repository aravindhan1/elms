#include "t.h"
#include "elms_recovery.h"

int main(void)
{
    elms_rec_cfg_t c = { 3, 300, 1000, 30000, 60 };
    const char *u[] = { "cron.service", "ssh.service" };
    elms_rec_t *r = elms_rec_create(&c, u, 2);
    CHECK(r != NULL);
    CHECK(elms_rec_on_failure(r, "other.service", 0).action == ELMS_REC_IGNORE);
    elms_rec_decision_t d = elms_rec_on_failure(r, "cron.service", 10000);
    CHECK(d.action == ELMS_REC_RESTART_AT && d.at_ms == 11000 && d.attempt == 1);
    elms_rec_on_attempt(r, "cron.service", 11000);
    d = elms_rec_on_failure(r, "cron.service", 15000);
    CHECK(d.action == ELMS_REC_RESTART_AT && d.at_ms == 17000 && d.attempt == 2);
    elms_rec_on_attempt(r, "cron.service", 17000);
    d = elms_rec_on_failure(r, "cron.service", 20000);
    CHECK(d.at_ms == 24000 && d.attempt == 3);
    elms_rec_on_attempt(r, "cron.service", 24000);
    CHECK(elms_rec_on_failure(r, "cron.service", 30000).action == ELMS_REC_GIVE_UP);
    CHECK(elms_rec_on_failure(r, "ssh.service", 30000).action == ELMS_REC_RESTART_AT);
    d = elms_rec_on_failure(r, "cron.service", 11000 + 300000);
    CHECK(d.action == ELMS_REC_RESTART_AT && d.attempt == 3);
    CHECK(elms_rec_on_failure(r, "cron.service", 24000 + 300000).action == ELMS_REC_RESTART_AT);
    elms_rec_destroy(r);

    elms_rec_cfg_t c2 = { 20, 86400, 1000, 4000, 60 };
    elms_rec_t *q = elms_rec_create(&c2, u, 1);
    for (int i = 0; i < 6; i++) elms_rec_on_attempt(q, "cron.service", 1000 + i);
    d = elms_rec_on_failure(q, "cron.service", 5000);
    CHECK(d.action == ELMS_REC_RESTART_AT && d.at_ms == 5000 + 4000);
    elms_rec_destroy(q);

    r = elms_rec_create(&c, u, 1);
    elms_rec_on_attempt(r, "cron.service", 1000); elms_rec_on_attempt(r, "cron.service", 2000); elms_rec_on_attempt(r, "cron.service", 3000);
    elms_rec_on_healthy(r, "cron.service", 4000);
    elms_rec_on_healthy(r, "cron.service", 4000 + 59000);
    CHECK(elms_rec_on_failure(r, "cron.service", 64000).action == ELMS_REC_GIVE_UP);
    elms_rec_on_healthy(r, "cron.service", 70000);
    elms_rec_on_healthy(r, "cron.service", 70000 + 60000);
    d = elms_rec_on_failure(r, "cron.service", 131000);
    CHECK(d.action == ELMS_REC_RESTART_AT && d.attempt == 1);
    elms_rec_destroy(r);
    CHECK(elms_rec_create(&c, u, 9) == NULL);
    T_DONE("test_recovery");
}
