#include "t.h"
#include <stdlib.h>
#include <string.h>
#include "elms_duration.h"

static long long ok(const char *s) { long long v = -1; return elms_parse_duration(s, &v) == 0 ? v : -1; }
int main(void)
{
    CHECK(ok("90s") == 90); CHECK(ok("15m") == 900); CHECK(ok("1h") == 3600);
    CHECK(ok("2d") == 172800); CHECK(ok("30d") == 2592000); CHECK(ok("1s") == 1);
    const char *bad[] = { "5", "5x", "-5m", "1.5h", "", "0s", "0m", "31d", "1234567890s",
                          "5mm", "5m ", " 5m", "m", "5M", "999999999d", NULL };
    for (int i = 0; bad[i]; i++) { long long v = 777; CHECK(elms_parse_duration(bad[i], &v) == -1); CHECK(v == 777); }
    long long v = 5; CHECK(elms_parse_duration(NULL, &v) == -1); CHECK(elms_parse_duration("5m", NULL) == -1);
    char *heap = malloc(2); heap[0] = '5'; heap[1] = 0;
    CHECK(elms_parse_duration(heap, &v) == -1); free(heap);
    T_DONE("test_cliutil");
}
