#ifndef ELMS_PROTO_H
#define ELMS_PROTO_H

#include <stddef.h>
#include <stdint.h>

#define ELMS_PROTO_MAGIC    0xE1u
#define ELMS_PROTO_VERSION  1u
#define ELMS_PROTO_HDR_LEN  12u
#define ELMS_PROTO_CRC_LEN  4u
#define ELMS_PROTO_OVERHEAD (ELMS_PROTO_HDR_LEN + ELMS_PROTO_CRC_LEN)
#define ELMS_PROTO_HARD_MAX_PAYLOAD (1024u * 1024u)

#define ELMS_FLAG_RESPONSE    0x01u
#define ELMS_FLAG_KNOWN_MASK  0x01u

typedef enum {
    ELMS_MSG_HELLO = 1,
    ELMS_MSG_HELLO_ACK,
    ELMS_MSG_AUTH,
    ELMS_MSG_GET_SYSINFO,
    ELMS_MSG_GET_NETWORK,
    ELMS_MSG_GET_PROCESSES,
    ELMS_MSG_GET_SERVICES,
    ELMS_MSG_SERVICE_ACTION,
    ELMS_MSG_GET_LOGS,
    ELMS_MSG_EVENT,
    ELMS_MSG_ERROR,
    ELMS_MSG_PING,
    ELMS_MSG_PONG,
    ELMS_MSG_GET_HISTORY,
    ELMS_MSG_GET_FAULTS,
    ELMS_MSG_RUN_DIAG,
    ELMS_MSG_TYPE_MAX = ELMS_MSG_RUN_DIAG
} elms_msg_type_t;

typedef enum {
    ELMS_PROTO_OK          =  0,
    ELMS_PROTO_NEED_MORE   =  1,    /* not an error: wait for more bytes */
    ELMS_PROTO_BAD_MAGIC   = -1,
    ELMS_PROTO_BAD_VERSION = -2,
    ELMS_PROTO_BAD_TYPE    = -3,
    ELMS_PROTO_BAD_FLAGS   = -4,
    ELMS_PROTO_TOO_LARGE   = -5,
    ELMS_PROTO_BAD_CRC     = -6,
    ELMS_PROTO_BAD_ARG     = -7
} elms_proto_result_t;

typedef struct {
    uint8_t        version;
    uint8_t        type;
    uint8_t        flags;
    uint32_t       request_id;
    uint32_t       payload_len;
    const uint8_t *payload;     /* points INTO the caller's buffer */
} elms_msg_t;

/* CRC-32 (IEEE, same as zlib). Pass 0 to start, or a previous result
 * to continue a running checksum. */
uint32_t elms_crc32_update(uint32_t crc, const void *data, size_t len);
uint32_t elms_crc32(const void *data, size_t len);

/* Build one frame in 'out'. Returns the frame length, or -1 on bad input
 * or if 'cap' is too small. */
int elms_proto_encode(uint8_t *out, size_t cap, uint8_t type, uint8_t flags,
                      uint32_t request_id, const void *payload,
                      uint32_t payload_len);

/* Try to decode ONE frame from the start of buf.
 *   ELMS_PROTO_OK        -> *out filled, *consumed = bytes used
 *   ELMS_PROTO_NEED_MORE -> call again after more bytes arrive
 *   negative             -> protocol violation: close the connection
 * 'out->payload' points into 'buf' and is valid until buf changes. */
int elms_proto_decode(const uint8_t *buf, size_t len, size_t max_payload,
                      elms_msg_t *out, size_t *consumed);

const char *elms_proto_strerror(int code);

#endif /* ELMS_PROTO_H */
