#ifndef ELMS_PROCESS_H
#define ELMS_PROCESS_H

#include <stddef.h>
#include <sys/types.h>

#define ELMS_PROC_NAME_MAX 32

/* ---- process listing ---- */
typedef struct {
    int           pid;
    int           ppid;
    char          state;
    char          name[ELMS_PROC_NAME_MAX];
    unsigned long rss_kb;
    double        cpu_seconds;
} elms_proc_info_t;

/* Returns 0 on success and sets *count. Entries beyond 'max' are not read. */
int elms_proc_list(elms_proc_info_t *out, size_t max, size_t *count);

/* ---- managed application ---- */
typedef enum {
    ELMS_APP_STOPPED,       /* not running, nothing pending */
    ELMS_APP_RUNNING,
    ELMS_APP_BACKOFF,       /* crashed, waiting to restart */
    ELMS_APP_FAILED         /* gave up */
} elms_app_state_t;

typedef struct {
    const char        *path;          /* absolute path, no PATH search */
    char *const       *argv;          /* argv[0] .. NULL, must outlive the app */
    int                max_restarts;
    unsigned           base_delay_ms;
    unsigned           max_delay_ms;
    unsigned           stable_ms;     /* ran this long => failure count resets */
    unsigned           stop_grace_ms; /* SIGTERM -> SIGKILL delay */
} elms_app_config_t;

typedef struct {
    elms_app_config_t cfg;
    elms_app_state_t  state;
    pid_t             pid;
    int               failures;
    int               stopping;
    long long         started_ms;
    long long         restart_at_ms;
    long long         kill_at_ms;
} elms_app_t;

typedef enum {
    ELMS_APP_EV_EXITED = 1,     /* child ended; see exit_code / signal */
    ELMS_APP_EV_RESTARTED       /* a new child was started */
} elms_app_event_type_t;

typedef struct {
    elms_app_event_type_t type;
    pid_t pid;
    int   exit_code;            /* EXITED, when it exited normally */
    int   signal;               /* EXITED, when killed by a signal (else 0) */
    int   restart_in_ms;        /* EXITED: -1 = no restart planned */
    int   gave_up;              /* EXITED: 1 = too many failures */
    int   failures;             /* consecutive failure count */
} elms_app_event_t;

int  elms_app_init(elms_app_t *app, const elms_app_config_t *cfg);
int  elms_app_start(elms_app_t *app);
void elms_app_stop(elms_app_t *app);        /* second call forces SIGKILL */

/* Returns 1 and fills *ev if something happened, else 0. Call in a loop
 * until it returns 0. */
int  elms_app_poll(elms_app_t *app, elms_app_event_t *ev);

/* Milliseconds until the library needs attention, or -1 for "no timer". */
int  elms_app_timeout_ms(const elms_app_t *app);

#endif /* ELMS_PROCESS_H */