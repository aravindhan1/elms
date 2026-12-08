#ifndef ELMS_REQ_H
#define ELMS_REQ_H
#include <stddef.h>
#include <stdint.h>
#include "elms_hist.h"

typedef struct { elms_hmetric_t metric; uint32_t last_s; int max_points; } elms_req_hist_t;
typedef struct { int active; uint32_t since_id; int limit; } elms_req_faults_t;

/* Return 0 and fill *out, or -1 with *why pointing to a constant message for the bad_request reply.
   Pure functions: no I/O, no allocation. An empty payload means defaults for faults, an error for the others. */
int elms_req_hist(const char *json, size_t n, elms_req_hist_t *out, const char **why);
int elms_req_faults(const char *json, size_t n, elms_req_faults_t *out, const char **why);
int elms_req_diag(const char *json, size_t n, char name[33], const char **why);
#endif
