#include "elms_duration.h"
#include <stddef.h>

int elms_parse_duration(const char *s, long long *seconds)
{
    if (!s || !seconds) return -1;
    size_t i = 0;
    long long v = 0;
    while (s[i] >= '0' && s[i] <= '9') {
        if (i >= 9) return -1;
        v = v * 10 + (s[i] - '0');
        i++;
    }
    if (i == 0) return -1;
    long long mul;
    switch (s[i]) {                 /* s[i] may be the NUL: falls to default, never reads s[i+1] */
    case 's': mul = 1; break;
    case 'm': mul = 60; break;
    case 'h': mul = 3600; break;
    case 'd': mul = 86400; break;
    default:  return -1;
    }
    if (s[i + 1] != '\0') return -1;
    long long total = v * mul;
    if (total < 1 || total > 30LL * 86400) return -1;
    *seconds = total;
    return 0;
}
