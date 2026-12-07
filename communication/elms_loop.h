#ifndef ELMS_LOOP_H
#define ELMS_LOOP_H

#include <stdint.h>
#include <sys/epoll.h>

typedef struct elms_watch elms_watch_t;
typedef void (*elms_fd_cb)(int fd, uint32_t events, void *arg);

typedef struct {
    int           epfd;
    int           running;
    elms_watch_t *dead;         /* removed watchers, freed after the batch */
} elms_loop_t;

int  elms_loop_init(elms_loop_t *l);
void elms_loop_close(elms_loop_t *l);

/* The loop never owns or closes the fd. Remove the watch BEFORE closing it.
 * elms_loop_close frees only watchers already deleted, so delete every watch before closing the loop. */
elms_watch_t *elms_loop_add(elms_loop_t *l, int fd, uint32_t events,
                            elms_fd_cb cb, void *arg);
int  elms_loop_mod(elms_loop_t *l, elms_watch_t *w, uint32_t events);
void elms_loop_del(elms_loop_t *l, elms_watch_t *w);    /* safe to repeat within one batch; pointer dangles after reap */

/* One epoll_wait plus its callbacks. Returns the number of events, or -1. */
int  elms_loop_run_once(elms_loop_t *l, int timeout_ms);
int  elms_loop_run(elms_loop_t *l);
void elms_loop_stop(elms_loop_t *l);                    /* call from a callback */

#endif /* ELMS_LOOP_H */
