#include <stdio.h>
#include <string.h>

#include "elms_json.h"

static int g_run, g_fail;
#define CHECK(c) do { g_run++; if (!(c)) { g_fail++; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

static int parse(const char *s, elms_jtok_t *t, int max)
{
    return elms_json_parse(s, strlen(s), t, max);
}

static void test_valid_and_invalid(void)
{
    static const char *ok[] = { "{}", "[]", "0", "-1.5e+3", "\"x\"", "true", "null",
        " { \"a\" : [ 1 , 2.5 , \"x\" ] } ", "[[[[[[[[1]]]]]]]]", "{\"a\":{\"b\":{\"c\":[]}}}" };
    static const char *bad[] = { "", "{", "}", "{\"a\"}", "{\"a\":}", "{\"a\":1,}", "[1,]", "[,1]",
        "{a:1}", "'x'", "01", "1.", ".5", "+1", "1e", "-", "tru", "nul", "\"abc", "\"a\\x\"",
        "\"\\u12G4\"", "{\"a\":1} x", "[1 2]", "{\"a\":1 \"b\":2}", "\"\x01\"", "[1,2", "{\"a\":[}" };
    elms_jtok_t t[64];

    for (size_t i = 0; i < sizeof(ok) / sizeof(ok[0]); i++)
        CHECK(parse(ok[i], t, 64) > 0);
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++)
        CHECK(parse(bad[i], t, 64) < 0);

    CHECK(parse("[[[[[[[[[1]]]]]]]]]", t, 64) == ELMS_JSON_E_DEPTH);
    CHECK(parse("[1,2,3]", t, 3) == ELMS_JSON_E_TOKENS);
    CHECK(parse("[1,2,3]", t, 4) == 4);
    CHECK(elms_json_parse(NULL, 0, t, 4) == ELMS_JSON_E_ARG);

    static char big[ELMS_JSON_MAX_LEN + 2];
    memset(big, ' ', sizeof(big));
    CHECK(elms_json_parse(big, sizeof(big), t, 4) == ELMS_JSON_E_TOOBIG);
}

static void test_access(void)
{
    const char *doc = "{\"s\":\"a\\\"b\\\\c\\n\\u00e9\\u20ac\",\"n\":42,\"f\":-2.5,\"b\":true,"
                      "\"z\":null,\"arr\":[1,2,3],\"o\":{\"k\":\"v\"}}";
    elms_jtok_t t[64];
    char out[64];
    long long n = 0;
    double d = 0;
    int b = 0;

    int cnt = parse(doc, t, 64);
    CHECK(cnt > 0 && t[0].type == ELMS_JT_OBJ && t[0].size == 7 && t[0].next == cnt);

    int v = elms_json_get(doc, t, 0, "s");
    CHECK(v > 0 && elms_json_str(doc, t, v, out, sizeof(out)) == 0);
    CHECK(strcmp(out, "a\"b\\c\n\xc3\xa9\xe2\x82\xac") == 0);
    CHECK(elms_json_str(doc, t, v, out, 3) == -1);

    CHECK(elms_json_int(doc, t, elms_json_get(doc, t, 0, "n"), &n) == 0 && n == 42);
    CHECK(elms_json_int(doc, t, elms_json_get(doc, t, 0, "f"), &n) == -1);
    CHECK(elms_json_dbl(doc, t, elms_json_get(doc, t, 0, "f"), &d) == 0 && d == -2.5);
    CHECK(elms_json_bool(doc, t, elms_json_get(doc, t, 0, "b"), &b) == 0 && b == 1);
    CHECK(t[elms_json_get(doc, t, 0, "z")].type == ELMS_JT_NULL);
    CHECK(elms_json_get(doc, t, 0, "missing") == -1);
    CHECK(elms_json_get(doc, t, elms_json_get(doc, t, 0, "arr"), "x") == -1);

    int a = elms_json_get(doc, t, 0, "arr");
    CHECK(a > 0 && t[a].type == ELMS_JT_ARR && t[a].size == 3);
    int j = a + 1, sum = 0;
    for (int i = 0; i < 3; i++, j = t[j].next) {
        elms_json_int(doc, t, j, &n);
        sum += (int)n;
    }
    CHECK(sum == 6);

    int o = elms_json_get(doc, t, 0, "o");
    v = elms_json_get(doc, t, o, "k");
    CHECK(v > 0 && elms_json_str(doc, t, v, out, sizeof(out)) == 0 && strcmp(out, "v") == 0);
    CHECK(parse("{\"x\":\"\\u0000\"}", t, 8) > 0 && elms_json_str("{\"x\":\"\\u0000\"}", t, 2, out, sizeof(out)) == -1);
}

static void test_writer(void)
{
    char buf[256];
    elms_jw_t w;

    elms_jw_init(&w, buf, sizeof(buf));
    elms_jw_obj_begin(&w);
    elms_jw_kint(&w, "a", 1);
    elms_jw_key(&w, "b");
    elms_jw_arr_begin(&w);
    elms_jw_bool(&w, 1);
    elms_jw_null(&w);
    elms_jw_str(&w, "x");
    elms_jw_arr_end(&w);
    elms_jw_key(&w, "c");
    elms_jw_obj_begin(&w);
    elms_jw_kdbl(&w, "d", 2.5, 2);
    elms_jw_obj_end(&w);
    elms_jw_obj_end(&w);
    CHECK(elms_jw_finish(&w) > 0);
    CHECK(strcmp(buf, "{\"a\":1,\"b\":[true,null,\"x\"],\"c\":{\"d\":2.50}}") == 0);

    elms_jw_init(&w, buf, sizeof(buf));
    elms_jw_str(&w, "a\"b\\c\n\x01\xc3\xa9");
    CHECK(elms_jw_finish(&w) > 0);
    CHECK(strcmp(buf, "\"a\\\"b\\\\c\\n\\u0001??\"") == 0);

    elms_jw_init(&w, buf, sizeof(buf));
    elms_jw_dbl(&w, 0.0 / 0.0, 1);
    CHECK(elms_jw_finish(&w) > 0 && strcmp(buf, "null") == 0);

    unsigned char guarded[24];
    memset(guarded, 0xAA, sizeof(guarded));
    elms_jw_init(&w, (char *)guarded, 8);
    elms_jw_obj_begin(&w);
    elms_jw_kstr(&w, "key", "a long value that does not fit");
    elms_jw_obj_end(&w);
    CHECK(elms_jw_finish(&w) == -1);
    for (int i = 8; i < 24; i++)
        CHECK(guarded[i] == 0xAA);

    elms_jw_init(&w, buf, sizeof(buf));
    elms_jw_obj_begin(&w);
    CHECK(elms_jw_finish(&w) == -1);
    elms_jw_init(&w, buf, sizeof(buf));
    for (int i = 0; i < 20; i++)
        elms_jw_arr_begin(&w);
    CHECK(elms_jw_finish(&w) == -1);
}

static void test_roundtrip(void)
{
    static char buf[8192];
    static elms_jtok_t t[256];
    elms_jw_t w;
    char key[16], want[16], got[16];

    elms_jw_init(&w, buf, sizeof(buf));
    elms_jw_obj_begin(&w);
    for (int i = 0; i < 50; i++) {
        snprintf(key, sizeof(key), "k%d", i);
        if (i % 2)
            elms_jw_kint(&w, key, i * 1000);
        else {
            snprintf(want, sizeof(want), "v%d", i);
            elms_jw_kstr(&w, key, want);
        }
    }
    elms_jw_obj_end(&w);
    int n = elms_jw_finish(&w);
    CHECK(n > 0);
    CHECK(elms_json_parse(buf, (size_t)n, t, 256) == 101);

    for (int i = 0; i < 50; i++) {
        snprintf(key, sizeof(key), "k%d", i);
        int v = elms_json_get(buf, t, 0, key);
        CHECK(v > 0);
        if (i % 2) {
            long long num = 0;
            CHECK(elms_json_int(buf, t, v, &num) == 0 && num == i * 1000);
        } else {
            snprintf(want, sizeof(want), "v%d", i);
            CHECK(elms_json_str(buf, t, v, got, sizeof(got)) == 0 && strcmp(got, want) == 0);
        }
    }
}

int main(void)
{
    test_valid_and_invalid();
    test_access();
    test_writer();
    test_roundtrip();
    printf("%d checks, %d failed\n", g_run, g_fail);
    return g_fail != 0;
}
