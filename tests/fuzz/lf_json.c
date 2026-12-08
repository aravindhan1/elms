#include <stddef.h>
#include <stdint.h>
#include "elms_json.h"

int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n)
{
    if (n <= 16384) {
        elms_jtok_t tok[256];
        (void)elms_json_parse((const char *)d, n, tok, 256);
    }
    return 0;
}
