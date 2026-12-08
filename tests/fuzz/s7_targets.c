#define _GNU_SOURCE
#include "s7_targets.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "elms_duration.h"
#include "elms_fault.h"
#include "elms_req.h"
#include "elms_roles.h"
#include "fleetconf.h"

void s7_target_run(int t, const uint8_t *in, size_t n)
{
    uint8_t *h = malloc(n ? n : 1);
    char *z = malloc(n + 1);
    if (!h || !z) abort();
    if (n) { memcpy(h, in, n); memcpy(z, in, n); }
    z[n] = '\0';
    char err[200] = "";
    const char *why = NULL;
    if (t == 0) { elms_tokens_t tk; (void)elms_tokens_parse(z, &tk, err, sizeof(err)); }
    else if (t == 1) { long long s = -7; (void)elms_parse_duration(z, &s); }
    else if (t == 2) { elms_req_hist_t r; (void)elms_req_hist((char *)h, n, &r, &why); }
    else if (t == 3) { elms_req_faults_t r; (void)elms_req_faults((char *)h, n, &r, &why); }
    else if (t == 4) { char nm[33]; (void)elms_req_diag((char *)h, n, nm, &why); }
    else if (t == 5) {
        char tmp[] = "/tmp/elms_lf5_XXXXXX";
        int fd = mkstemp(tmp);
        if (fd >= 0) {
            if (n) (void)write(fd, in, n);
            close(fd);
            elms_faults_t *fl = elms_faults_create(tmp, 64, NULL, NULL);
            if (fl) { (void)elms_faults_load(fl, 1700000000u); elms_faults_destroy(fl); }
            unlink(tmp);
        }
    } else if (t == 6) { elms_fleet_t fl; (void)elms_fleet_parse(z, &fl, err, sizeof(err)); }
    free(h);
    free(z);
}
