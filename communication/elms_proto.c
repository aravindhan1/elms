#include "elms_proto.h"

#include <string.h>

static void put_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static uint32_t get_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8)  |  (uint32_t)p[3];
}

uint32_t elms_crc32_update(uint32_t crc, const void *data, size_t len)
{
    const uint8_t *p = data;

    crc = ~crc;
    while (len--) {
        crc ^= *p++;
        for (int k = 0; k < 8; k++)
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

uint32_t elms_crc32(const void *data, size_t len)
{
    return elms_crc32_update(0, data, len);
}

int elms_proto_encode(uint8_t *out, size_t cap, uint8_t type, uint8_t flags,
                      uint32_t request_id, const void *payload,
                      uint32_t payload_len)
{
    if (out == NULL || (payload == NULL && payload_len != 0))
        return -1;
    if (type == 0 || type > ELMS_MSG_TYPE_MAX)
        return -1;
    if ((flags & ~ELMS_FLAG_KNOWN_MASK) != 0)
        return -1;
    if (payload_len > ELMS_PROTO_HARD_MAX_PAYLOAD)
        return -1;

    size_t total = ELMS_PROTO_OVERHEAD + (size_t)payload_len;
    if (cap < total)
        return -1;

    out[0] = ELMS_PROTO_MAGIC;
    out[1] = ELMS_PROTO_VERSION;
    out[2] = type;
    out[3] = flags;
    put_be32(out + 4, payload_len);
    put_be32(out + 8, request_id);
    if (payload_len != 0)
        memcpy(out + ELMS_PROTO_HDR_LEN, payload, payload_len);

    size_t body = ELMS_PROTO_HDR_LEN + (size_t)payload_len;
    put_be32(out + body, elms_crc32(out, body));
    return (int)total;
}

int elms_proto_decode(const uint8_t *buf, size_t len, size_t max_payload,
                      elms_msg_t *out, size_t *consumed)
{
    if (consumed != NULL)
        *consumed = 0;
    if (out == NULL || consumed == NULL || (buf == NULL && len != 0))
        return ELMS_PROTO_BAD_ARG;
    if (max_payload > ELMS_PROTO_HARD_MAX_PAYLOAD)
        max_payload = ELMS_PROTO_HARD_MAX_PAYLOAD;

    /* Reject as early as the first wrong byte: no waiting for a full
     * header from a peer that is clearly not speaking our protocol. */
    if (len >= 1 && buf[0] != ELMS_PROTO_MAGIC)
        return ELMS_PROTO_BAD_MAGIC;
    if (len >= 2 && buf[1] != ELMS_PROTO_VERSION)
        return ELMS_PROTO_BAD_VERSION;
    if (len >= 3 && (buf[2] == 0 || buf[2] > ELMS_MSG_TYPE_MAX))
        return ELMS_PROTO_BAD_TYPE;
    if (len >= 4 && (buf[3] & ~ELMS_FLAG_KNOWN_MASK) != 0)
        return ELMS_PROTO_BAD_FLAGS;
    if (len < ELMS_PROTO_HDR_LEN)
        return ELMS_PROTO_NEED_MORE;

    uint32_t plen = get_be32(buf + 4);
    if (plen > max_payload)                 /* BEFORE waiting for the payload */
        return ELMS_PROTO_TOO_LARGE;

    size_t body  = ELMS_PROTO_HDR_LEN + (size_t)plen;
    size_t total = body + ELMS_PROTO_CRC_LEN;
    if (len < total)
        return ELMS_PROTO_NEED_MORE;

    if (get_be32(buf + body) != elms_crc32(buf, body))
        return ELMS_PROTO_BAD_CRC;

    out->version     = buf[1];
    out->type        = buf[2];
    out->flags       = buf[3];
    out->request_id  = get_be32(buf + 8);
    out->payload_len = plen;
    out->payload     = buf + ELMS_PROTO_HDR_LEN;
    *consumed = total;
    return ELMS_PROTO_OK;
}

const char *elms_proto_strerror(int code)
{
    switch (code) {
    case ELMS_PROTO_OK:          return "ok";
    case ELMS_PROTO_NEED_MORE:   return "incomplete frame";
    case ELMS_PROTO_BAD_MAGIC:   return "bad magic";
    case ELMS_PROTO_BAD_VERSION: return "bad version";
    case ELMS_PROTO_BAD_TYPE:    return "bad type";
    case ELMS_PROTO_BAD_FLAGS:   return "bad flags";
    case ELMS_PROTO_TOO_LARGE:   return "payload too large";
    case ELMS_PROTO_BAD_CRC:     return "bad checksum";
    case ELMS_PROTO_BAD_ARG:     return "bad argument";
    default:                     return "unknown";
    }
}
