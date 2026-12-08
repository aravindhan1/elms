#ifndef ELMS_DIAG_H
#define ELMS_DIAG_H
#include <stddef.h>
#include <stdint.h>

typedef struct {
    const char *name, *desc;
    int         min_role;
    const char *exe[5];
    const char *argv[10];
    uint32_t    timeout_ms, max_out;
    int         keep_tail;
} elms_diag_entry_t;

const elms_diag_entry_t *elms_diag_find(const char *name);
const elms_diag_entry_t *elms_diag_table(size_t *n);
int elms_diag_enabled(const char *csv, const char *name);
#endif
