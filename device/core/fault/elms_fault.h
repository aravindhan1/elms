#ifndef ELMS_FAULT_H
#define ELMS_FAULT_H
#include <stddef.h>
#include <stdint.h>

typedef enum { ELMS_FS_DETECTED = 1, ELMS_FS_RECORDED, ELMS_FS_CLASSIFIED, ELMS_FS_NOTIFIED,
               ELMS_FS_RECOVERING, ELMS_FS_RESOLVED, ELMS_FS_RECOVERY_FAILED } elms_fstate_t;
typedef enum { ELMS_SEV_INFO = 0, ELMS_SEV_WARNING, ELMS_SEV_ERROR, ELMS_SEV_CRITICAL } elms_sev_t;

typedef struct {
    uint32_t id;
    char     key[64];
    uint8_t  sev, state;
    uint32_t opened_ts, updated_ts, resolved_ts, count;
    char     detail[96];
} elms_fault_t;

#define ELMS_FAULTS_OPEN_MAX   32
#define ELMS_FAULTS_TOTAL_MAX  288

typedef void (*elms_fault_hook)(const elms_fault_t *f, const char *ev, void *arg);
typedef struct elms_faults elms_faults_t;

elms_faults_t *elms_faults_create(const char *state_path, uint32_t max_file_kb, elms_fault_hook hook, void *arg);
void elms_faults_destroy(elms_faults_t *f);
int  elms_faults_load(elms_faults_t *f, uint32_t now);
int  elms_fault_raise(elms_faults_t *f, const char *key, int sev, const char *detail, uint32_t now);
int  elms_fault_recovering(elms_faults_t *f, const char *key, const char *detail, uint32_t now);
int  elms_fault_failed(elms_faults_t *f, const char *key, const char *detail, uint32_t now);
int  elms_fault_resolve(elms_faults_t *f, const char *key, const char *detail, uint32_t now);
int  elms_faults_list(const elms_faults_t *f, int active_only, uint32_t since_id, int limit, elms_fault_t *out, int max);
int  elms_faults_active(const elms_faults_t *f, int *worst_sev);
uint32_t elms_faults_last_id(const elms_faults_t *f);
uint32_t elms_faults_persist_errors(const elms_faults_t *f);
int  elms_fault_key_ok(const char *key);
#endif
