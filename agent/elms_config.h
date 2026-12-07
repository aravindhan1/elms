#ifndef ELMS_CONFIG_H
#define ELMS_CONFIG_H

#include <stddef.h>

#define ELMS_CFG_MAX_MOUNTS   4
#define ELMS_CFG_MAX_SERVICES 8
#define ELMS_CFG_SVC_START    0x1u
#define ELMS_CFG_SVC_STOP     0x2u
#define ELMS_CFG_SVC_RESTART  0x4u

typedef struct {
    char     device_id[32];
    char     bind_ip[16];                   /* "" = all interfaces */
    int      port;
    int      sample_ms;
    int      idle_timeout_ms;               /* 0 = never */
    int      max_clients;
    char     mounts[ELMS_CFG_MAX_MOUNTS][64];
    int      n_mounts;
    double   cpu_warn, mem_warn, disk_crit;
    int      alert_samples;
    int      allow_service_actions;
    char     auth_token[132];
    int      auth_timeout_ms;
    char     audit_log[256];
    char     helper_sock[256];
    int      tls_enabled;
    int      tls_require_client_cert;
    char     tls_ca_cert[256];
    char     tls_cert_file[256];
    char     tls_key_file[256];
    char     svc_name[ELMS_CFG_MAX_SERVICES][64];
    unsigned svc_allowed[ELMS_CFG_MAX_SERVICES];   /* ELMS_CFG_SVC_* bits; 0 = status only */
    int      n_services;
} elms_config_t;

void elms_config_defaults(elms_config_t *c);
/* Applies defaults, then the text. 0 = ok, -1 = error with "line N: ..." in err. */
int  elms_config_parse(const char *text, elms_config_t *c, char *err, size_t errlen);
int  elms_config_check_perms(const char *path, char *err, size_t errlen);
int  elms_config_load(const char *path, elms_config_t *c, char *err, size_t errlen);

#endif /* ELMS_CONFIG_H */
