#include <stdio.h>
#include <string.h>

#include "elms_config.h"

static int g_run, g_fail;
#define CHECK(c) do { g_run++; if (!(c)) { g_fail++; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

static void test_valid(void)
{
    const char *txt =
        "# sample\n"
        "[agent]\n"
        "device_id = RPI-001\n"
        "bind = 127.0.0.1\n"
        "listen_port = 5566\n"
        "sample_interval_ms = 500\n"
        "idle_timeout_ms = 15000\n"
        "max_clients = 4\n"
        "[thresholds]\n"
        "cpu_warn = 90\n"
        "mem_warn = 75\n"
        "disk_crit = 95\n"
        "alert_samples = 3\n"
        "[disks]\n"
        "mounts = /, /boot\n"
        "[services]\n"
        "ssh.service = status, restart\n"
        "cron.service = status\n"
        "[security]\n"
        "allow_service_actions = yes\n";
    elms_config_t c;
    char err[128];

    CHECK(elms_config_parse(txt, &c, err, sizeof(err)) == 0);
    CHECK(strcmp(c.device_id, "RPI-001") == 0);
    CHECK(strcmp(c.bind_ip, "127.0.0.1") == 0);
    CHECK(c.port == 5566 && c.sample_ms == 500 && c.idle_timeout_ms == 15000 && c.max_clients == 4);
    CHECK(c.cpu_warn == 90 && c.mem_warn == 75 && c.disk_crit == 95 && c.alert_samples == 3);
    CHECK(c.n_mounts == 2 && strcmp(c.mounts[0], "/") == 0 && strcmp(c.mounts[1], "/boot") == 0);
    CHECK(c.n_services == 2 && c.svc_allowed[0] == ELMS_CFG_SVC_RESTART && c.svc_allowed[1] == 0);
    CHECK(c.allow_service_actions == 1);
}

static void test_errors(void)
{
    static const char *bad[] = {
        "port = 5555\n",                                   /* key outside section */
        "[unknown]\na = 1\n",                               /* unknown section */
        "[agent\nport = 5555\n",                            /* unclosed section */
        "[agent]\nbadline\n",                               /* missing '=' */
        "[agent]\nunknown_key = 1\n",                       /* unknown key */
        "[agent]\ndevice_id = bad id!\n",                   /* invalid device_id */
        "[agent]\nbind = 999.999.999.999\n",                /* invalid IPv4 */
        "[agent]\nlisten_port = 70000\n",                   /* out of range */
        "[thresholds]\ncpu_warn = 0\n",                     /* out of range */
        "[disks]\nmounts = relative/path\n",                /* mount not starting with / */
        "[services]\nnginx = status\n",                     /* missing .service */
        "[services]\nssh.service = status\nssh.service = status\n", /* duplicate */
        "[services]\nssh.service = reload\n",               /* unknown verb */
        "[security]\nallow_service_actions = maybe\n"       /* not yes/no */
    };
    elms_config_t c;
    char err[128];

    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        err[0] = '\0';
        CHECK(elms_config_parse(bad[i], &c, err, sizeof(err)) == -1);
        CHECK(strncmp(err, "line ", 5) == 0);
    }
    CHECK(elms_config_load("/nonexistent/elms/agent.conf", &c, err, sizeof(err)) == -1);
}

int main(void)
{
    test_valid();
    test_errors();
    printf("%d checks, %d failed\n", g_run, g_fail);
    return g_fail != 0;
}
