#include "elms_diag.h"
#include <string.h>

#define KB 1024u
static const elms_diag_entry_t T[] = {
 {"df","filesystem usage",2,{"/usr/bin/df","/bin/df",0},{"df","-h","-x","tmpfs","-x","devtmpfs",0},3000,8*KB,0},
 {"uptime","uptime",2,{"/usr/bin/uptime","/bin/uptime",0},{"uptime","-p",0},2000,1*KB,0},
 {"free","memory usage",2,{"/usr/bin/free","/bin/free",0},{"free","-h",0},2000,2*KB,0},
 {"ip-addr","interface addresses",2,{"/usr/sbin/ip","/sbin/ip","/usr/bin/ip","/bin/ip",0},{"ip","-br","addr",0},2000,4*KB,0},
 {"ip-route","routing table",2,{"/usr/sbin/ip","/sbin/ip","/usr/bin/ip","/bin/ip",0},{"ip","route",0},2000,4*KB,0},
 {"systemd-failed","failed units",2,{"/usr/bin/systemctl","/bin/systemctl",0},{"systemctl","--failed","--no-pager","--plain",0},4000,8*KB,0},
 {"pi-throttled","Raspberry Pi throttle flags",2,{"/usr/bin/vcgencmd","/opt/vc/bin/vcgencmd",0},{"vcgencmd","get_throttled",0},2000,1*KB,0},
 {"dmesg-tail","kernel warnings and errors",3,{"/usr/bin/dmesg","/bin/dmesg",0},{"dmesg","-T","--level=err,warn,crit,alert,emerg",0},3000,32*KB,1},
 {"journal-agent","agent journal",3,{"/usr/bin/journalctl","/bin/journalctl",0},{"journalctl","-u","elms-agent.service","-n","200","--no-pager","-o","short-iso",0},5000,32*KB,1},
 {"journal-helper","helper journal",3,{"/usr/bin/journalctl","/bin/journalctl",0},{"journalctl","-u","elms-helper.service","-n","200","--no-pager","-o","short-iso",0},5000,32*KB,1},
#ifdef ELMS_DIAG_TEST
 {"test-echo","test",2,{"/bin/echo","/usr/bin/echo",0},{"echo","hello",0},2000,1*KB,0},
 {"test-exit3","test",2,{"/bin/sh","/usr/bin/sh",0},{"sh","-c","exit 3",0},2000,1*KB,0},
 {"test-sleep","test",2,{"/bin/sleep","/usr/bin/sleep",0},{"sleep","30",0},500,1*KB,0},
 {"test-flood","test",2,{"/usr/bin/yes","/bin/yes",0},{"yes",0},2000,4*KB,1},
 {"test-signal","test",2,{"/bin/sh","/usr/bin/sh",0},{"sh","-c","kill -9 $$",0},2000,1*KB,0},
#endif
};

const elms_diag_entry_t *elms_diag_table(size_t *n) { if (n) *n = sizeof T / sizeof T[0]; return T; }

const elms_diag_entry_t *elms_diag_find(const char *name)
{
    if (!name) return NULL;
    for (size_t i = 0; i < sizeof T / sizeof T[0]; i++) if (!strcmp(T[i].name, name)) return &T[i];
    return NULL;
}

int elms_diag_enabled(const char *csv, const char *name)
{
    if (!csv || !name || !*name) return 0;
    size_t nl = strlen(name);
    const char *p = csv;
    while (*p) {
        while (*p == ' ' || *p == ',') p++;
        const char *s = p;
        while (*p && *p != ',') p++;
        const char *e = p;
        while (e > s && e[-1] == ' ') e--;
        if ((size_t)(e - s) == nl && !memcmp(s, name, nl)) return 1;
    }
    return 0;
}
