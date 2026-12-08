#include <stddef.h>
#include <stdint.h>
#include "elms_proto.h"

int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n)
{
    elms_msg_t msg;
    size_t used = 0;
    (void)elms_proto_decode(d, n, &msg, &used);
    return 0;
}
