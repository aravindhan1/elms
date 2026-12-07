#include <stdio.h>
#include <unistd.h>

#include "elms_proto.h"

int main(void)
{
    static uint8_t buf[70000];
    size_t len = 0;
    ssize_t n;

    while (len < sizeof(buf) &&
           (n = read(STDIN_FILENO, buf + len, sizeof(buf) - len)) > 0)
        len += (size_t)n;

    size_t off = 0;
    int count = 0;

    while (off < len) {
        elms_msg_t m;
        size_t used = 0;
        int r = elms_proto_decode(buf + off, len - off, 65536, &m, &used);

        if (r != ELMS_PROTO_OK) {
            printf("stopped at offset %zu: %s\n", off, elms_proto_strerror(r));
            return 1;
        }
        printf("frame %d: type=%u flags=0x%02x request_id=%u payload=%u bytes\n",
               ++count, m.type, m.flags, m.request_id, m.payload_len);
        off += used;
    }
    printf("%d frame(s), %zu bytes\n", count, len);
    return 0;
}
