#ifndef ELMS_HCALL_H
#define ELMS_HCALL_H

#include <stddef.h>
#include <stdint.h>
#include "elms_loop.h"

/* status: 0 ok, -1 helper error, -2 timeout, -3 helper unreachable */
typedef void (*elms_hcall_cb)(int status, const uint8_t *resp, size_t n, void *arg);
typedef struct elms_hcall elms_hcall_t;

elms_hcall_t *elms_hcall_create(elms_loop_t *loop, const char *sock_path);
int  elms_hcall_submit(elms_hcall_t *h, const void *req, size_t n, int timeout_ms,
                       elms_hcall_cb cb, void *arg); /* 0 queued, -1 queue full */
int  elms_hcall_pending(const elms_hcall_t *h);
void elms_hcall_destroy(elms_hcall_t *h);

#endif /* ELMS_HCALL_H */
