# ELMS CLI Exit Codes

| Symbol | Code | Meaning |
| :--- | :---: | :--- |
| `RC_OK` | 0 | Command succeeded |
| `RC_USAGE` | 1 | Invalid CLI arguments or usage error |
| `RC_CONNECT` | 2 | TCP connection or DNS resolution failure |
| `RC_REQUEST` | 3 | Request timeout or transport I/O error |
| `RC_REMOTE` | 4 | Agent rejected request with a generic remote error |
| `RC_BADREPLY` | 5 | Malformed or unexpected JSON payload from agent |
| `RC_TLS` | 6 | TLS handshake or certificate verification failure |
| `RC_AUTH` | 7 | Authentication token rejected (`unauthorized`) |
| `RC_FORBIDDEN` | 8 | Role or service policy denied the operation (`forbidden` / `denied`) |
| `RC_UNSUPPORTED` | 9 | Agent does not advertise the required capability |
| `RC_PARTIAL` | 10 | `fleet`: at least one device succeeded and at least one failed |
| `RC_CONFIG` | 11 | Invalid `fleet.conf` or insecure key/token file permissions |
