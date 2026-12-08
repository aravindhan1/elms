/* Parsers of the three new request payloads. Depends on the bounded JSON parser of Section 5. */
#include "t.h"
#include <string.h>
#include "elms_req.h"

#define H(s, r)  elms_req_hist((s), strlen(s), &(r), &why)
#define F(s, r)  elms_req_faults((s), strlen(s), &(r), &why)
#define D(s)     elms_req_diag((s), strlen(s), nm, &why)

int main(void)
{
    const char *why = NULL;
    elms_req_hist_t h; elms_req_faults_t f; char nm[33];

    CHECK(H("{\"metric\":\"cpu\",\"last_s\":3600}", h) == 0);
    CHECK(h.metric == ELMS_HM_CPU && h.last_s == 3600 && h.max_points == 120);
    CHECK(H("{\"metric\":\"tx\",\"last_s\":10,\"max_points\":600}", h) == 0 && h.metric == ELMS_HM_TX && h.last_s == 10 && h.max_points == 600);
    CHECK(H("{\"metric\":\"temp\",\"last_s\":86400,\"max_points\":10,\"extra\":1}", h) == 0 && h.last_s == 86400 && h.max_points == 10);
    CHECK(H("{\"metric\":\"cpu\",\"last_s\":9}", h) == -1 && why != NULL);
    CHECK(H("{\"metric\":\"cpu\",\"last_s\":86401}", h) == -1);
    CHECK(H("{\"metric\":\"cpu\",\"last_s\":60,\"max_points\":9}", h) == -1);
    CHECK(H("{\"metric\":\"cpu\",\"last_s\":60,\"max_points\":601}", h) == -1);
    CHECK(H("{\"metric\":\"cpu\"}", h) == -1);
    CHECK(H("{\"last_s\":60}", h) == -1);
    CHECK(H("{\"metric\":\"gpu\",\"last_s\":60}", h) == -1);
    CHECK(H("{\"metric\":5,\"last_s\":60}", h) == -1);
    CHECK(H("{\"metric\":\"cpu\",\"last_s\":\"60\"}", h) == -1);
    CHECK(H("{\"metric\":\"cpu\",\"last_s\":1.5}", h) == -1);
    CHECK(H("[1,2]", h) == -1);
    CHECK(H("{bad", h) == -1);
    CHECK(elms_req_hist("", 0, &h, &why) == -1);
    CHECK(elms_req_hist(NULL, 0, &h, &why) == -1);

    CHECK(elms_req_faults("", 0, &f, &why) == 0 && f.active == 1 && f.since_id == 0 && f.limit == 50);
    CHECK(F("{}", f) == 0 && f.active == 1 && f.limit == 50);
    CHECK(F("{\"active\":false,\"since_id\":7,\"limit\":100}", f) == 0 && f.active == 0 && f.since_id == 7 && f.limit == 100);
    CHECK(F("{\"limit\":0}", f) == -1);
    CHECK(F("{\"limit\":101}", f) == -1);
    CHECK(F("{\"since_id\":-1}", f) == -1);
    CHECK(F("{\"active\":1}", f) == -1);
    CHECK(F("{\"active\":\"yes\"}", f) == -1);
    CHECK(F("[]", f) == -1);

    CHECK(D("{\"name\":\"df\"}") == 0 && !strcmp(nm, "df"));
    CHECK(D("{\"name\":\"df;id\"}") == 0 && !strcmp(nm, "df;id"));
    CHECK(D("{\"name\":\"\"}") == -1);
    CHECK(D("{\"name\":\"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\"}") == -1);
    CHECK(D("{\"name\":7}") == -1);
    CHECK(D("") == -1);
    T_DONE("test_req");
}
