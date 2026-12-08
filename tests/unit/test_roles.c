#define _GNU_SOURCE
#include "t.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include "elms_roles.h"

#define H1 "1111111111111111111111111111111111111111111111111111111111111111"
#define H2 "2222222222222222222222222222222222222222222222222222222222222222"
#define H3 "3333333333333333333333333333333333333333333333333333333333333333"

static int parse(const char *t, char *err) { elms_tokens_t x; return elms_tokens_parse(t, &x, err, 128); }

int main(void)
{
    char err[128] = "";
    elms_tokens_t t;
    CHECK(elms_tokens_parse("# c\r\nadmin:" H1 ":a1\r\n\nviewer:" H2 ":v.1_x-\noperator:" H3 ":op\n", &t, err, sizeof err) == 0);
    CHECK(t.n == 3 && t.e[0].role == ELMS_ROLE_ADMIN && !strcmp(t.e[1].name, "v.1_x-") && t.e[0].token[0] == 0x11);
    CHECK(parse("root:" H1 ":a\n", err) == -1);
    CHECK(parse("admin:" H1 "0:a\n", err) == -1);
    CHECK(parse("admin:11:a\n", err) == -1);
    CHECK(parse("admin:" "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA" ":a\n", err) == -1);
    CHECK(parse("admin:" H1 ":\n", err) == -1);
    CHECK(parse("admin:" H1 ":a b\n", err) == -1);
    CHECK(parse("admin:" H1 ":aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\n", err) == -1);
    CHECK(parse("admin:" H1 ":a:extra\n", err) == -1);
    CHECK(parse("viewer:" H1 ":a\n", err) == -1);
    CHECK(parse("admin:" H1 ":a\nviewer:" H2 ":a\n", err) == -1);
    CHECK(parse("admin:" H1 ":a\nviewer:" H1 ":b\n", err) == -1);
    CHECK(strstr(err, "line 2") != NULL && strstr(err, "1111") == NULL);
    char longl[300]; memset(longl, 'x', sizeof longl); longl[299] = 0;
    CHECK(parse(longl, err) == -1);
    char big[8192] = "";
    for (int i = 0; i < 17; i++) { char l[100]; snprintf(l, sizeof l, "admin:%064x:n%d\n", i + 1, i); strcat(big, l); }
    CHECK(parse(big, err) == -1);

    CHECK(elms_tokens_parse("admin:" H1 ":a\nviewer:" H2 ":v\noperator:" H3 ":o\n", &t, err, sizeof err) == 0);
    uint8_t k[32];
    for (int i = 0; i < 3; i++) { memset(k, 0x11 * (i + 1), 32); CHECK(elms_tokens_match(&t, k) == i); }
    memset(k, 0x33, 32); k[31] ^= 1; CHECK(elms_tokens_match(&t, k) == -1);
    memset(k, 0, 32); CHECK(elms_tokens_match(&t, k) == -1);

    elms_tokens_t n2; int map[ELMS_TOKENS_MAX];
    CHECK(elms_tokens_parse("admin:" H1 ":a\noperator:" H2 ":v\n", &n2, err, sizeof err) == 0);
    elms_tokens_reconcile(&t, &n2, map);
    CHECK(map[0] == 0 && map[1] == 1 && map[2] == -1 && n2.e[map[1]].role == ELMS_ROLE_OPERATOR);

    elms_tokens_t lg;
    CHECK(elms_tokens_legacy(H1, &lg) == 0 && lg.n == 1 && lg.e[0].role == ELMS_ROLE_ADMIN && !strcmp(lg.e[0].name, "legacy"));
    CHECK(elms_tokens_legacy("zz", &lg) == -1);

    uint8_t b[4];
    CHECK(elms_hex_decode("0aff", 4, b) == 0 && b[0] == 0x0a && b[1] == 0xff);
    CHECK(elms_hex_decode("0AFF", 4, b) == -1 && elms_hex_decode("0af", 3, b) == -1);

    for (int r = 0; r <= 3; r++) for (int ty = 0; ty <= 17; ty++) {
        int want = (r != 0) && ty >= 1 && ty <= 16 && !(r == 1 && (ty == 8 || ty == 16));
        CHECK(elms_role_can((elms_role_t)r, ty) == want);
    }
    CHECK(!elms_role_can_action(ELMS_ROLE_VIEWER, 0) && elms_role_can_action(ELMS_ROLE_OPERATOR, 0));
    CHECK(elms_role_can_action(ELMS_ROLE_OPERATOR, 2) && !elms_role_can_action(ELMS_ROLE_OPERATOR, 1));
    CHECK(elms_role_can_action(ELMS_ROLE_ADMIN, 1) && !elms_role_can_action(ELMS_ROLE_ADMIN, 3));

    char path[] = "/tmp/elms_tokXXXXXX";
    int fd = mkstemp(path); CHECK(fd >= 0);
    const char *txt = "admin:" H1 ":a\n"; CHECK(write(fd, txt, strlen(txt)) > 0); close(fd);
    chmod(path, 0640); CHECK(elms_tokens_load(path, &t, err, sizeof err) == 0 && t.n == 1);
    chmod(path, 0660); CHECK(elms_tokens_load(path, &t, err, sizeof err) == -1);
    chmod(path, 0604); CHECK(elms_tokens_load(path, &t, err, sizeof err) == -1);
    chmod(path, 0610); CHECK(elms_tokens_load(path, &t, err, sizeof err) == -1);
    chmod(path, 0600); CHECK(elms_tokens_load("/nonexistent/x", &t, err, sizeof err) == -1);
    unlink(path);
    T_DONE("test_roles");
}
