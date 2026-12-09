#ifndef ELMS_NETWORK_H
#define ELMS_NETWORK_H

#include <stddef.h>
#include <stdint.h>

#define ELMS_IFNAME_MAX 16
#define ELMS_MAC_MAX    18
#define ELMS_IP_MAX     16

typedef struct {
    char     name[ELMS_IFNAME_MAX];
    char     mac[ELMS_MAC_MAX];     /* empty string if none */
    char     ipv4[ELMS_IP_MAX];     /* empty string if none */
    int      is_up;                 /* IFF_UP: enabled by admin */
    int      is_running;            /* IFF_RUNNING: link is working */
    uint64_t rx_bytes;
    uint64_t tx_bytes;
} elms_net_iface_t;

typedef enum {
    ELMS_NET_LINK_CHANGED = 1,
    ELMS_NET_LINK_REMOVED,
    ELMS_NET_ADDR_ADDED,
    ELMS_NET_ADDR_REMOVED
} elms_net_event_type_t;

typedef struct {
    elms_net_event_type_t type;
    char name[ELMS_IFNAME_MAX];
    int  is_up;                     /* valid for link events */
    int  is_running;                /* valid for link events */
    char ipv4[ELMS_IP_MAX];         /* valid for address events */
} elms_net_event_t;

/* Fill up to 'max' entries. On success returns 0 and sets *count. */
int elms_net_list(elms_net_iface_t *out, size_t max, size_t *count);

/* Returns a non-blocking Netlink fd, or -1 on error. Close it with close(). */
int elms_net_event_open(void);

/* Read pending events (does not block). Returns 0 on success, with *count
 * possibly 0, and -1 on a real error. Events beyond 'max' are dropped. */
int elms_net_event_read(int fd, elms_net_event_t *out, size_t max,
                        size_t *count);

#endif /* ELMS_NETWORK_H */