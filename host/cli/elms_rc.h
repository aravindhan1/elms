#ifndef ELMS_RC_H
#define ELMS_RC_H

enum {
    RC_OK          = 0,
    RC_USAGE       = 1,
    RC_CONNECT     = 2,
    RC_REQUEST     = 3,
    RC_REMOTE      = 4,
    RC_BADREPLY    = 5,
    RC_TLS         = 6,
    RC_AUTH        = 7,
    RC_FORBIDDEN   = 8,
    RC_UNSUPPORTED = 9,
    RC_PARTIAL     = 10,
    RC_CONFIG      = 11
};

#endif /* ELMS_RC_H */
