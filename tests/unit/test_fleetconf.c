#include "t.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "fleetconf.h"

int main(void)
{
    elms_fleet_t f;
    char err[200] = "";

    const char *good =
        "[defaults]\n"
        "ca = ~/pki/ca.crt\n"
        "port = 5555\n"
        "timeout_ms = 2500\n"
        "ssh_user = pi\n"
        "[node1]\n"
        "host = 10.117.255.1\n"
        "[node2]\n"
        "host = node2.local\n"
        "port = 5556\n"
        "ssh_user = elms-admin\n"
        "ssh_port = 2222\n";

    setenv("HOME", "/home/tester", 1);
    CHECK(elms_fleet_parse(good, &f, err, sizeof(err)) == 0);
    CHECK(f.n_dev == 2);
    CHECK(strcmp(f.dev[0].name, "node1") == 0 && strcmp(f.dev[0].host, "10.117.255.1") == 0);
    CHECK(f.dev[0].port == 5555 && f.dev[0].timeout_ms == 2500);
    CHECK(strcmp(f.dev[0].ca, "/home/tester/pki/ca.crt") == 0);
    CHECK(strcmp(f.dev[1].name, "node2") == 0 && f.dev[1].port == 5556 && f.dev[1].ssh_port == 2222);
    CHECK(elms_fleet_find(&f, "node2") == &f.dev[1]);
    CHECK(elms_fleet_find(&f, "node9") == NULL);

    /* Rejections */
    CHECK(elms_fleet_parse("[defaults]\nhost = 1.2.3.4\n", &f, err, sizeof(err)) == -1);
    CHECK(elms_fleet_parse("[node1]\nport = 5555\n", &f, err, sizeof(err)) == -1);
    CHECK(elms_fleet_parse("[BAD_NAME]\nhost = 1.2.3.4\n", &f, err, sizeof(err)) == -1);
    CHECK(elms_fleet_parse("[node1]\nhost = -oProxyCommand=bad\n", &f, err, sizeof(err)) == -1);
    CHECK(elms_fleet_parse("[node1]\nhost = 1.2.3.4\nssh_user = -root\n", &f, err, sizeof(err)) == -1);
    CHECK(elms_fleet_parse("[node1]\nhost = 1.2.3.4\ntimeout_ms = 100\n", &f, err, sizeof(err)) == -1);

    /* File permissions check (0600 vs 0644) */
    char dir[] = "/tmp/elms_tfleet_XXXXXX";
    CHECK(mkdtemp(dir) != NULL);
    char tokp[256], cfgp[256];
    snprintf(tokp, sizeof(tokp), "%s/tok", dir);
    snprintf(cfgp, sizeof(cfgp), "%s/fleet.conf", dir);

    FILE *fp = fopen(tokp, "w");
    CHECK(fp != NULL);
    fprintf(fp, "1111111111111111111111111111111111111111111111111111111111111111\n");
    fclose(fp);
    chmod(tokp, 0644);

    fp = fopen(cfgp, "w");
    CHECK(fp != NULL);
    fprintf(fp, "[node1]\nhost = 127.0.0.1\ntoken_file = %s\n", tokp);
    fclose(fp);
    chmod(cfgp, 0600);

    CHECK(elms_fleet_load(cfgp, &f, err, sizeof(err)) == -1);
    chmod(tokp, 0600);
    CHECK(elms_fleet_load(cfgp, &f, err, sizeof(err)) == 0);
    chmod(cfgp, 0664);
    CHECK(elms_fleet_load(cfgp, &f, err, sizeof(err)) == -1);

    unlink(tokp);
    unlink(cfgp);
    rmdir(dir);

    T_DONE("test_fleetconf");
}
