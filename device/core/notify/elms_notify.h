#ifndef ELMS_NOTIFY_H
#define ELMS_NOTIFY_H

/* Send a state string to systemd via NOTIFY_SOCKET.
   No-op returning 0 when NOTIFY_SOCKET is unset or empty. */
int elms_notify(const char *state);

/* Half of WATCHDOG_USEC in milliseconds, or 0 if watchdog is unset
   or WATCHDOG_PID names a different process. */
int elms_watchdog_interval_ms(void);

#endif /* ELMS_NOTIFY_H */
