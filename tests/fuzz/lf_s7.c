#include <stddef.h>
#include <stdint.h>
#include "s7_targets.h"
#ifndef TARGET
#define TARGET 0
#endif
int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n) { if (n <= 8192) s7_target_run(TARGET, d, n); return 0; }
