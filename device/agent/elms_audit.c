#define _GNU_SOURCE

#include "elms_audit.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "elms_json.h"

struct elms_audit {
    int  fd;
    char path[256];
};

elms_audit_t *elms_audit_open(const char *path)
{
    if (path == NULL || path[0] == '\0' || strlen(path) >= 256)
        return NULL;

    int fd = open(path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0640);
    if (fd < 0)
        return NULL;

    elms_audit_t *au = calloc(1, sizeof(*au));
    if (au == NULL) {
        close(fd);
        return NULL;
    }
    au->fd = fd;
    snprintf(au->path, sizeof(au->path), "%s", path);
    return au;
}

int elms_audit_reopen(elms_audit_t *au)
{
    if (au == NULL || au->path[0] == '\0')
        return -1;
    int nfd = open(au->path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0640);
    if (nfd < 0)
        return -1;
    if (au->fd >= 0)
        close(au->fd);
    au->fd = nfd;
    return 0;
}

void elms_audit_close(elms_audit_t *au)
{
    if (au == NULL)
        return;
    if (au->fd >= 0)
        close(au->fd);
    free(au);
}

int elms_audit_write(elms_audit_t *au, int sync, const char *peer,
                     const char *client, const char *event,
                     const char *detail, const char *result)
{
    if (au == NULL || au->fd < 0)
        return -1;

    char line[768];
    elms_jw_t w;
    elms_jw_init(&w, line, sizeof(line) - 1);
    elms_jw_obj_begin(&w);
    elms_jw_kint(&w, "ts", (long long)time(NULL));
    elms_jw_kstr(&w, "peer", peer ? peer : "-");
    elms_jw_kstr(&w, "client", client ? client : "-");
    elms_jw_kstr(&w, "event", event ? event : "unknown");
    elms_jw_kstr(&w, "detail", detail ? detail : "");
    elms_jw_kstr(&w, "result", result ? result : "");
    elms_jw_obj_end(&w);

    int n = elms_jw_finish(&w);
    if (n < 0)
        return -1;
    line[n++] = '\n';

    size_t off = 0;
    while (off < (size_t)n) {
        ssize_t wr = write(au->fd, line + off, (size_t)n - off);
        if (wr < 0) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        off += (size_t)wr;
    }
    if (sync && fsync(au->fd) != 0)
        return -1;
    return 0;
}
