#ifndef ELMS_SSH_H
#define ELMS_SSH_H

#include "fleetconf.h"

/* Launch an interactive SSH session to the given fleet device and log
 * session start/end events to ~/.local/state/elms/shell.log. */
int elms_ssh_run(const elms_fleet_dev_t *d);

#endif /* ELMS_SSH_H */
