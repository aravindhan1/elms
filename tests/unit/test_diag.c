#include "t.h"
#include <string.h>
#include "elms_diag.h"

int main(void)
{
    size_t n; const elms_diag_entry_t *t = elms_diag_table(&n);
    CHECK(n >= 10);
    for (size_t i = 0; i < n; i++) {
        const char *nm = t[i].name; size_t l = strlen(nm);
        CHECK(l >= 1 && l <= 32);
        for (size_t k = 0; k < l; k++) CHECK((nm[k] >= 'a' && nm[k] <= 'z') || (nm[k] >= '0' && nm[k] <= '9') || nm[k] == '-');
        CHECK(t[i].exe[0] != NULL);
        for (int e = 0; t[i].exe[e]; e++) CHECK(t[i].exe[e][0] == '/');
        CHECK(t[i].argv[0] != NULL && t[i].max_out <= 32 * 1024 && t[i].timeout_ms > 0 && t[i].timeout_ms <= 5000);
        CHECK(t[i].min_role == 2 || t[i].min_role == 3);
        for (int a = 0; t[i].argv[a]; a++) {
#ifndef ELMS_DIAG_TEST
            CHECK(strpbrk(t[i].argv[a], ";|&$`<>\\\"'*?(){}[]!\n ") == NULL);
#endif
        }
    }
    CHECK(elms_diag_find("df") && elms_diag_find("dmesg-tail")->min_role == 3 && elms_diag_find("dmesg-tail")->keep_tail == 1);
    CHECK(!elms_diag_find("DF") && !elms_diag_find("d") && !elms_diag_find("df ") && !elms_diag_find("") && !elms_diag_find(NULL) && !elms_diag_find("df;id"));
#ifndef ELMS_DIAG_TEST
    CHECK(!elms_diag_find("test-echo") && !elms_diag_find("test-flood"));
#else
    CHECK(elms_diag_find("test-echo") && elms_diag_find("test-flood"));
#endif
    CHECK(elms_diag_enabled("df, uptime ,free", "uptime") && elms_diag_enabled("df,uptime", "df"));
    CHECK(!elms_diag_enabled("df,uptime", "up") && !elms_diag_enabled("", "df") && !elms_diag_enabled(NULL, "df") && !elms_diag_enabled("dff", "df"));
    T_DONE("test_diag");
}
