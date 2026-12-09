#define _GNU_SOURCE

#include "elms_loop.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct elms_watch {
    int           fd;
    int           dead;
    elms_fd_cb    cb;
    void         *arg;
    elms_watch_t *next_dead;
};

int elms_loop_init(elms_loop_t *l)
{
    if (l == NULL)
        return -1;
    memset(l, 0, sizeof(*l));
    l->epfd = epoll_create1(EPOLL_CLOEXEC);
    return (l->epfd < 0) ? -1 : 0;
}

static void reap_dead(elms_loop_t *l)
{
    while (l->dead != NULL) {
        elms_watch_t *w = l->dead;
        l->dead = w->next_dead;
        free(w);
    }
}

void elms_loop_close(elms_loop_t *l)
{
    if (l == NULL)
        return;
    reap_dead(l);
    if (l->epfd >= 0)
        close(l->epfd);
    l->epfd = -1;
}

elms_watch_t *elms_loop_add(elms_loop_t *l, int fd, uint32_t events,
                            elms_fd_cb cb, void *arg)
{
    if (l == NULL || fd < 0 || cb == NULL)
        return NULL;

    elms_watch_t *w = calloc(1, sizeof(*w));
    if (w == NULL)
        return NULL;
    w->fd  = fd;
    w->cb  = cb;
    w->arg = arg;

    struct epoll_event ev;
    memset(&ev, 0, sizeof(ev));
    ev.events = events;
    ev.data.ptr = w;
    if (epoll_ctl(l->epfd, EPOLL_CTL_ADD, fd, &ev) != 0) {
        free(w);
        return NULL;
    }
    return w;
}

int elms_loop_mod(elms_loop_t *l, elms_watch_t *w, uint32_t events)
{
    if (l == NULL || w == NULL || w->dead)
        return -1;

    struct epoll_event ev;
    memset(&ev, 0, sizeof(ev));
    ev.events = events;
    ev.data.ptr = w;
    return epoll_ctl(l->epfd, EPOLL_CTL_MOD, w->fd, &ev);
}

void elms_loop_del(elms_loop_t *l, elms_watch_t *w)
{
    if (l == NULL || w == NULL || w->dead)
        return;

    epoll_ctl(l->epfd, EPOLL_CTL_DEL, w->fd, NULL);
    w->dead = 1;                        /* events already fetched will skip it */
    w->next_dead = l->dead;
    l->dead = w;                        /* the memory stays valid until reap */
}

int elms_loop_run_once(elms_loop_t *l, int timeout_ms)
{
    struct epoll_event evs[32];

    int n = epoll_wait(l->epfd, evs, 32, timeout_ms);
    if (n < 0)
        return (errno == EINTR) ? 0 : -1;

    for (int i = 0; i < n; i++) {
        elms_watch_t *w = evs[i].data.ptr;
        if (!w->dead)
            w->cb(w->fd, evs[i].events, w->arg);
    }
    reap_dead(l);
    return n;
}

int elms_loop_run(elms_loop_t *l)
{
    l->running = 1;
    while (l->running)
        if (elms_loop_run_once(l, -1) < 0)
            return -1;
    return 0;
}

void elms_loop_stop(elms_loop_t *l)
{
    l->running = 0;
}
