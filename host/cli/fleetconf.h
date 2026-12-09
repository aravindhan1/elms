#ifndef ELMS_FLEETCONF_H
#define ELMS_FLEETCONF_H

#include <stddef.h>

#define ELMS_FLEET_MAX_DEVICES 8

typedef struct {
    char name[20];
    char host[128];
    int  port;
    int  timeout_ms;
    char token_file[256];
    char ca[256];
    char cert[256];
    char key[256];
    char ssh_user[36];
    int  ssh_port;
    char ssh_key[256];
} elms_fleet_dev_t;

typedef struct {
    elms_fleet_dev_t defaults;
    elms_fleet_dev_t dev[ELMS_FLEET_MAX_DEVICES];
    int              n_dev;
} elms_fleet_t;

void elms_fleet_defaults(elms_fleet_t *f);
int  elms_fleet_parse(const char *text, elms_fleet_t *f, char *err, size_t errlen);
int  elms_fleet_load(const char *path, elms_fleet_t *f, char *err, size_t errlen);
const elms_fleet_dev_t *elms_fleet_find(const elms_fleet_t *f, const char *name);
int  elms_fleet_check_secret_perms(const char *path, char *err, size_t errlen);
int  elms_fleet_valid_ssh_host(const char *s);
int  elms_fleet_valid_ssh_user(const char *s);

#endif /* ELMS_FLEETCONF_H */
