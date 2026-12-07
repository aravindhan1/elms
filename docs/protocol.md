# ELMS Wire Protocol (v1)

## Frame Layout (16 bytes overhead)

| Offset | Size | Field | Description |
|---:|---:|---|---|
| 0 | 1 | `magic` | Fixed `0xE1` protocol identifier |
| 1 | 1 | `version` | Protocol version (`1`) |
| 2 | 1 | `type` | Message type (`1..13`) |
| 3 | 1 | `flags` | Bit `0` = `RESPONSE` (`0x01`); bits `1..7` reserved (`0`) |
| 4 | 4 | `payload_len` | Payload length `N` in big-endian (`uint32_t`) |
| 8 | 4 | `request_id` | Request/response correlation ID in big-endian (`uint32_t`) |
| 12 | `N` | `payload` | UTF-8 / binary payload bytes |
| `12+N` | 4 | `crc32` | IEEE CRC-32 over bytes `0 .. 11+N` in big-endian (`uint32_t`) |

## Message Types

1. `HELLO` (1)
2. `HELLO_ACK` (2)
3. `AUTH` (3)
4. `GET_SYSINFO` (4)
5. `GET_NETWORK` (5)
6. `GET_PROCESSES` (6)
7. `GET_SERVICES` (7)
8. `SERVICE_ACTION` (8)
9. `GET_LOGS` (9)
10. `EVENT` (10)
11. `ERROR` (11)
12. `PING` (12)
13. `PONG` (13)

## Error Policy & Payload Limits

* **Error policy:** `ELMS_PROTO_OK` (`0`) dispatches the message; `ELMS_PROTO_NEED_MORE` (`1`) waits for more bytes. Any negative result (`BAD_MAGIC`, `BAD_VERSION`, `BAD_TYPE`, `BAD_FLAGS`, `TOO_LARGE`, `BAD_CRC`, `BAD_ARG`) immediately closes the TCP connection with no stream resynchronization attempts.
* **Agent incoming request limit (`max_payload`):** **4 KB (`4096` bytes)** — controller requests are small commands, protecting the Pi agent from memory exhaustion.
* **Controller incoming response limit (`max_payload`):** **256 KB (`262144` bytes)** — fits full process/service lists while enforcing a strict bound below the **1 MiB** (`1048576` bytes) hard protocol ceiling.

## Keepalive

* The agent/server library answers `ELMS_MSG_PING` (`12`) directly with `ELMS_MSG_PONG` (`13`, `ELMS_FLAG_RESPONSE`, echoing `request_id` and payload) without passing keepalives to application callbacks.
* The agent enforces a **30 s** (`30000` ms) idle timeout per client connection; a controller must send `PING` at least every **10 s** when otherwise idle.

## Requests and replies

* A request frame carries a non-zero `request_id` (`1..UINT32_MAX`) and `flags = 0`.
* A normal reply carries `ELMS_FLAG_RESPONSE` (`0x01`) and echoes the matching `request_id`.
* When the agent refuses a request, it responds with `ELMS_MSG_ERROR` (`11`), `ELMS_FLAG_RESPONSE`, and the matching `request_id`.
* Asynchronous notifications from the agent use `ELMS_MSG_EVENT` (`10`) with `flags = 0` and `request_id = 0`.
* A controller must discard any `ELMS_FLAG_RESPONSE` frame whose `request_id` does not match an active request (e.g., late replies to timed-out requests).

## Section 6: Mutual TLS 1.3 & Session Authentication
- All TCP traffic on port `5555` is wrapped in TLS 1.2/1.3 (`elms_tls`) with mutual X.509 certificate verification against `/etc/elms/certs/ca.crt`.
- Immediately after the TLS handshake completes, the controller sends `ELMS_MSG_AUTH` (`{"token":"<64-hex>","client":"elms-cli"}`).
- The agent verifies the token in constant time (`CRYPTO_memcmp`). Any non-`AUTH` request prior to authentication is rejected with `ELMS_MSG_ERROR` (`code: "unauthorized"`) and closed.
- Privilege-separated service control (`SERVICE_ACTION`) is forwarded by the unprivileged `elms` daemon over `/run/elms/helper.sock` (`AF_UNIX`, `SOCK_SEQPACKET`, mode `0660`, `root:elms`) to `elms-helper`, which verifies `SO_PEERCRED` and `/etc/elms/agent.conf` allowlist rules before executing `systemctl` and writing `fsync`-backed JSONL records to `/var/log/elms/audit.log`.
