#include "t.h"
#include <string.h>
#include "elms_config.h"

static int P(const char *txt, elms_config_t *c, char *err) { return elms_config_parse(txt, c, err, 200); }

int main(void)
{
    elms_config_t c; char err[200] = "";
    elms_config_defaults(&c);
    CHECK(c.svc_poll_s == 10 && c.hist_samples == 3600 && c.faults_max_kb == 256 && c.rec_max_restarts == 3);
    CHECK(c.rec_window_s == 300 && c.rec_backoff_ms == 1000 && c.rec_backoff_max_ms == 30000 && c.rec_stable_s == 60);
    CHECK(!strcmp(c.faults_state_file, "/var/lib/elms/faults.jsonl") && c.diag_enabled[0] == 0 && c.token_file[0] == 0);

    CHECK(P("[agent]\nsvc_poll_s = 5\n[security]\ntoken_file = /etc/elms/tokens\n[history]\nsamples = 1200\n"
            "[faults]\nstate_file = /tmp/f.jsonl\nmax_file_kb = 64\n"
            "[services]\ncron.service = status, start, restart, watch\nssh.service = status, watch\n"
            "[recovery]\nauto_restart = cron.service\nmax_restarts = 5\nwindow_s = 60\nbackoff_ms = 500\nbackoff_max_ms = 8000\nstable_s = 30\n"
            "[diag]\nenabled = df, uptime ,ip-addr\n", &c, err) == 0);
    CHECK(c.svc_poll_s == 5 && !strcmp(c.token_file, "/etc/elms/tokens") && c.hist_samples == 1200);
    CHECK(!strcmp(c.faults_state_file, "/tmp/f.jsonl") && c.faults_max_kb == 64);
    CHECK(c.n_services == 2 && (c.svc_allowed[0] & ELMS_CFG_SVC_WATCH) && (c.svc_allowed[0] & ELMS_CFG_SVC_RESTART));
    CHECK(c.n_rec_units == 1 && !strcmp(c.rec_unit[0], "cron.service") && c.rec_max_restarts == 5 && c.rec_window_s == 60);
    CHECK(c.rec_backoff_ms == 500 && c.rec_backoff_max_ms == 8000 && c.rec_stable_s == 30);
    CHECK(!strcmp(c.diag_enabled, "df,uptime,ip-addr"));

    CHECK(P("[security]\nauth_token = 1111111111111111111111111111111111111111111111111111111111111111\n", &c, err) == 0);
    CHECK(P("", &c, err) == 0);

    CHECK(P("[security]\ntoken_file = /x\nauth_token = 1111111111111111111111111111111111111111111111111111111111111111\n", &c, err) == -1
          && strstr(err, "cannot both") != NULL);
    CHECK(P("[security]\ntoken_file = relative\n", &c, err) == -1 && strstr(err, "line 2") != NULL);
    CHECK(P("[diag]\nenabled = df, rm-rf\n", &c, err) == -1 && strstr(err, "unknown diagnostic") && strstr(err, "line 2"));
    CHECK(P("[diag]\nenabled = test-echo\n", &c, err) == -1);
    CHECK(P("[services]\ncron.service = status, start\n[recovery]\nauto_restart = cron.service\n", &c, err) == -1
          && strstr(err, "restart verb") && strstr(err, "line 4"));
    CHECK(P("[recovery]\nauto_restart = cron.service\n", &c, err) == -1 && strstr(err, "not listed"));
    CHECK(P("[services]\ncron.service = status, restart\n[recovery]\nauto_restart = cron.service\n", &c, err) == 0);
    CHECK(P("[recovery]\nauto_restart = cron.service\n[services]\ncron.service = restart\n", &c, err) == 0);
    CHECK(P("[recovery]\nbackoff_ms = 5000\nbackoff_max_ms = 1000\n", &c, err) == -1 && strstr(err, "backoff_max_ms"));
    CHECK(P("[history]\nsamples = 599\n", &c, err) == -1);
    CHECK(P("[history]\nsamples = 86401\n", &c, err) == -1);
    CHECK(P("[faults]\nmax_file_kb = 15\n", &c, err) == -1);
    CHECK(P("[recovery]\nmax_restarts = 21\n", &c, err) == -1);
    CHECK(P("[recovery]\nwindow_s = 9\n", &c, err) == -1);
    CHECK(P("[recovery]\nstable_s = 4\n", &c, err) == -1);
    CHECK(P("[agent]\nsvc_poll_s = 1\n", &c, err) == -1);
    CHECK(P("[agent]\nsvc_poll_s = 301\n", &c, err) == -1);
    CHECK(P("[history]\nbogus = 1\n", &c, err) == -1 && strstr(err, "unknown key"));
    CHECK(P("[faults]\nbogus = 1\n", &c, err) == -1);
    CHECK(P("[recovery]\nbogus = 1\n", &c, err) == -1);
    CHECK(P("[diag]\nbogus = 1\n", &c, err) == -1);
    CHECK(P("[services]\ncron.service = status, reboot\n", &c, err) == -1 && strstr(err, "watch"));
    CHECK(P("[recovery]\nauto_restart = a.service,b.service,c.service,d.service,e.service,f.service,g.service,h.service,i.service\n", &c, err) == -1);
    T_DONE("test_cfg7");
}
