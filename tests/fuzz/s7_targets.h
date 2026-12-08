#ifndef ELMS_S7_TARGETS_H
#define ELMS_S7_TARGETS_H

#include <stddef.h>
#include <stdint.h>

void s7_target_run(int t, const uint8_t *in, size_t n);

#endif
