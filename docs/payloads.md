# ELMS JSON Payload Specification (v1)

All payloads are UTF-8/ASCII JSON objects. Replies carry `ELMS_FLAG_RESPONSE` (`0x01`) and echo the request's `request_id`. Unknown JSON keys in a request are ignored; wrong field types return `bad_request`.

| Request | Request body | Reply type | Reply body |
|---|---|---|---|
| `HELLO` | `{"client":"..","proto":1}` | `HELLO_ACK` | `{"device_id":"RPI-001","agent":"0.1.0","proto":1,"uptime_s":N}` |
| `GET_SYSINFO` | empty | `GET_SYSINFO` | `{"cpu_percent":23.5,"mem_percent":41.2,"uptime_s":N,"load":[a,b,c],"temp_c":48.3,"disk":[{"mount":"/","total_bytes":N,"used_bytes":N,"used_percent":36.8}]}` |
| `GET_NETWORK` | empty | `GET_NETWORK` | `{"interfaces":[{"name":"wlan0","mac":"..","ipv4":"..","up":true,"running":true,"rx_bytes":N,"tx_bytes":N}]}` |
| `GET_PROCESSES` | optional `{"filter":"x","limit":1..1000,"sort":"pid"\|"rss"\|"cpu"}` | `GET_PROCESSES` | `{"processes":[{"pid":N,"ppid":N,"state":"S","name":"..","rss_kb":N,"cpu_s":1.23}],"count":N,"total":N,"truncated":bool}` |
| `GET_SERVICES` | empty | `GET_SERVICES` | `{"services":[{"name":"..","state":"active","can_start":b,"can_stop":b,"can_restart":b}],"actions_enabled":bool}` |
| `SERVICE_ACTION` | `{"service":"x.service","action":"start"\|"stop"\|"restart"}` | `SERVICE_ACTION` | `{"service":"..","action":"..","result":"ok","state":".."}` |
| `GET_LOGS` | optional `{"since_id":N,"limit":1..256}` | `GET_LOGS` | `{"entries":[ENTRY...],"last_id":N}` |

* **ENTRY / EVENT:** `{"id":N,"ts":epoch_seconds,"severity":"info"|"warning"|"error"|"critical","source":"net"|"sys"|"svc"|"agent","msg":".."}`. An `EVENT` frame has `flags = 0` and `request_id = 0`.
* **Errors:** `ELMS_MSG_ERROR` with `ELMS_FLAG_RESPONSE` and the request's `request_id`. Body: `{"code":"..","message":".."}` where `code` is one of `bad_request`, `unknown_type`, `disabled`, `denied`, `failed`, `too_large`, `internal`.
* **Unsupported in v0.1:** `AUTH` and client-sent `EVENT` frames return `unknown_type`.
