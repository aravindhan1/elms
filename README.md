# ELMS: Embedded Linux Management System

> A lightweight, modular, network-enabled framework written in C to **monitor, diagnose and manage Embedded Linux devices remotely**.

![Language](https://img.shields.io/badge/language-C11-blue)
![Platform](https://img.shields.io/badge/target-Raspberry%20Pi%204-red)
![Host](https://img.shields.io/badge/host-Ubuntu%2024.04-orange)
![Status](https://img.shields.io/badge/status-in%20development-yellow)
![License](https://img.shields.io/badge/license-MIT-green)

---

## Table of Contents

1. [Overview](#1-overview)
2. [Problem Statement](#2-problem-statement)
3. [Features](#3-features)
4. [System Architecture](#4-system-architecture)
5. [Repository Structure](#5-repository-structure)
6. [Modules in Detail](#6-modules-in-detail)
7. [Communication Protocol](#7-communication-protocol)
8. [Getting Started](#8-getting-started)
9. [Usage (CLI)](#9-usage-cli)
10. [Security Design](#10-security-design)
11. [Testing and Validation](#11-testing-and-validation)
12. [Performance Measurements](#12-performance-measurements)
13. [Linux Concepts Demonstrated](#13-linux-concepts-demonstrated)
14. [Development Roadmap](#14-development-roadmap)
15. [Buildroot Embedded Image](#15-buildroot-embedded-image)
16. [Web Dashboard (Phase 2)](#16-web-dashboard-phase-2)
17. [Design Decisions](#17-design-decisions)
18. [Troubleshooting](#18-troubleshooting)
19. [Contributing](#19-contributing)
20. [License](#20-license)

---

## 1. Overview

ELMS is a two-part management system for Embedded Linux devices:

| Component | Runs on | Role |
|---|---|---|
| **ELMS Agent** (`elms-agent`) | Embedded device (Raspberry Pi 4) | Background daemon that monitors the device, detects faults, executes approved actions and answers controller requests |
| **ELMS Controller** (`elms-cli`) | Engineer's laptop (Ubuntu 24.04) | Command-line tool that connects to agents over TCP/IP and displays status, runs diagnostics and issues management commands |

```
+--------------------+      TCP/IP (Ethernet)      +-----------------------+
|  ELMS Controller   | <-------------------------> |      ELMS Agent      |
|  (Ubuntu laptop)   |   framed binary/JSON msgs   |   (Raspberry Pi 4)   |
+--------------------+                             +-----------+-----------+
                                                               |
                                                    Linux kernel (/proc, /sys,
                                                    Netlink, signals, systemd)
```

The project is built almost entirely in **C** using direct Linux system calls and kernel interfaces rather than wrapping shell commands.

## 2. Problem Statement

A company deploys many Linux-based embedded devices across different sites. Engineers need to answer, remotely:

- Which devices are online?
- How much CPU, RAM and storage is each device using?
- Are the network interfaces up? Did a link flap?
- Which applications are running, and did any crash?
- Is the filesystem healthy?
- Can a device be diagnosed and recovered without physically visiting it?

ELMS provides a single, secure, lightweight way to do this.

## 3. Features

### Implemented / Planned

- [ ] **System monitoring**: CPU %, memory %, uptime, load average, disk usage, CPU temperature
- [ ] **Network management**: interface discovery, IP/MAC, link state, RX/TX counters, routes, live link events via Netlink
- [ ] **Process and service management**: process list, crash detection, approved start/stop/restart
- [ ] **Event-driven TCP communication** using `epoll`, with multi-client support and reconnect logic
- [ ] **Diagnostics and fault management**: detect, record, classify, notify, recover, verify
- [ ] **Threshold alerts** with historical ring-buffer storage
- [ ] **Controller CLI** (`elms-cli`)
- [ ] **TLS encryption and device authentication**
- [ ] **Allowlisted command set** with role-based permissions and audit log
- [ ] **systemd integration** (`elms-agent.service`)
- [ ] **Custom Buildroot image**
- [ ] **Automated unit, integration and stress tests**
- [ ] **Web dashboard** (Phase 2, secondary)

## 4. System Architecture

```
+----------------------------------------------------------+
|              ELMS Controller (Ubuntu laptop)             |
|   CLI parser | Connection manager | Report formatter     |
+------------------------------+---------------------------+
                               |  TCP + TLS
+------------------------------v---------------------------+
|                    ELMS Agent (Raspberry Pi)             |
|                                                          |
|  +-----------+ +-----------+ +-----------+ +-----------+ |
|  |  System   | |  Network  | |  Process  | |Diagnostics| |
|  |  Monitor  | |  Manager  | |  Manager  | |  Engine   | |
|  +-----+-----+ +-----+-----+ +-----+-----+ +-----+-----+ |
|        |             |             |             |       |
|  +-----v-------------v-------------v-------------v-----+ |
|  |        Event bus (eventfd / timerfd / epoll)        | |
|  +------------------------+----------------------------+ |
|  +------------------------v----------------------------+ |
|  |     Communication Engine (sockets, framing, TLS)    | |
|  +-----------------------------------------------------+ |
+------------------------------+---------------------------+
                               |
+------------------------------v---------------------------+
|  Linux: syscalls | /proc | /sys | Netlink | systemd      |
+------------------------------+---------------------------+
|  Hardware: Cortex-A72 | Ethernet | RAM | Storage          |
+----------------------------------------------------------+
```

### Agent runtime model

A single main thread runs an `epoll` loop that multiplexes:

- the TCP listening socket and client sockets
- a `timerfd` for periodic sampling (CPU, memory, disk)
- the Netlink socket for network events
- a `signalfd` for `SIGTERM`, `SIGINT`, `SIGCHLD`
- an `eventfd` for internal events from worker threads

Blocking or slow work (for example service restarts) is handed to a small worker thread pool so the event loop stays responsive.

## 5. Repository Structure

```
ELMS/
├── device/                             # Deployable target-device binaries, libs & packaging
│   ├── agent/                          # elms-agent daemon (main, config, audit, hcall)
│   ├── helper/                         # elms-helper privileged daemon (SO_PEERCRED, systemctl/diag)
│   ├── server/                         # Device-side epoll loop & TCP/TLS server (libelms_server)
│   ├── core/                           # Device-side monitoring, control, fault & security modules
│   │   ├── auth/                       # Constant-time token verification & generation
│   │   ├── fault/                      # Fault lifecycle state machine & JSONL persistence
│   │   ├── history/                    # Metric ring buffer & downsampling
│   │   ├── mgmt/                       # Request validators (history, faults, diag)
│   │   ├── network/                    # libelms_network (Netlink, interface stats)
│   │   ├── notify/                     # systemd sd_notify & watchdog helper
│   │   ├── process/                    # libelms_process (/proc walker, supervisor)
│   │   ├── recovery/                   # Auto-restart backoff & stability tracker
│   │   ├── roles/                      # RBAC roles & token file parser/reconciler
│   │   ├── service/                    # Allowlisted systemctl control
│   │   └── system/                     # libelms_system (CPU, RAM, disk, uptime, temp)
│   └── deploy/                         # Device config, systemd units, logrotate & install scripts
├── host/                               # Operator workstation software (controller laptop)
│   ├── cli/                            # elms-cli & fleet.conf parser
│   ├── client/                         # Host-side connection manager (elms_link)
│   ├── ssh/                            # Interactive SSH session launcher & audit logger
│   ├── tui/                            # elms-fleet-tui.py live curses fleet monitor
│   └── scripts/                        # Host fleet deployment & QEMU ARM64 lab scripts
├── shared/                             # Wire protocol & utilities shared by device/ and host/
│   ├── proto/                          # Frame layout (0xE1), encode/decode, CRC-32
│   ├── transport/                      # Buffered socket/TLS I/O & monotonic clock
│   ├── json/                           # Zero-alloc bounded JSON writer & parser
│   ├── diag/                           # Allowlisted diagnostic command catalog
│   └── util/                           # Duration string parser
├── tools/                              # Standalone debug & probing utilities
├── tests/                              # Unit, integration, stress & libFuzzer suites
├── scripts/                            # Build, test, Valgrind, cert-gen & CI scripts
├── docs/                               # Protocol, payload, exit-code specs & evidence
├── experiments/                        # Early Linux system-programming prototypes
├── Makefile                            # Modular build (`make device`, `make host`, `make all`)
└── README.md
```

Each library in `device/`, `host/`, and `shared/` builds as a standalone static library with strict compile-time include boundaries.

## 6. Modules in Detail

### Module 1: System Monitoring Engine (`libelms_system.a`)

| Metric | Source | Method |
|---|---|---|
| CPU utilization | `/proc/stat` | Delta of successive jiffy counters |
| Memory utilization | `/proc/meminfo` | `(MemTotal - MemAvailable) / MemTotal` |
| Uptime | `/proc/uptime` | Parse first field |
| Load average | `/proc/loadavg` | Parse three averages |
| Disk usage | `statvfs()` | Block counts per mount point |
| Temperature | `/sys/class/thermal/thermal_zone0/temp` | Millidegree to degree conversion |
| Per-process info | `/proc/[pid]/stat`, `status` | State, RSS, CPU ticks |

Includes a fixed-size ring buffer for history and configurable threshold alerts.

**Public API (sketch):**

```c
typedef struct {
    double cpu_percent;
    double mem_percent;
    uint64_t uptime_sec;
    double load1, load5, load15;
    double temp_c;           /* NAN if unsupported */
} elms_sys_snapshot_t;

int elms_sys_init(void);
int elms_sys_sample(elms_sys_snapshot_t *out);
int elms_sys_disk_usage(const char *mount, elms_disk_t *out);
```

### Module 2: Network Management Engine (`libelms_network.a`)

- Enumerate interfaces with `getifaddrs()` and `RTM_GETLINK` / `RTM_GETADDR`
- Read MAC address and flags via `ioctl(SIOCGIFHWADDR, SIOCGIFFLAGS)`
- RX/TX counters from `/sys/class/net/<if>/statistics/`
- Subscribe to `RTMGRP_LINK | RTMGRP_IPV4_IFADDR | RTMGRP_IPV4_ROUTE` for **live events** (cable unplugged, IP changed)
- Read the routing table and default gateway
- Connectivity probe (gateway ping via raw/ICMP socket or TCP connect)
- Advanced: set IP, bring interface up/down, add/remove routes through Netlink

### Module 3: Process and Service Management Engine (`libelms_process.a`)

- Process discovery by walking `/proc`
- Launch managed applications with `fork()` + `execve()`
- Crash detection through `SIGCHLD` + `waitpid(WNOHANG)`, including exit code and terminating signal
- Resource usage per process (RSS, CPU ticks)
- Approved service start/stop/restart via systemd (D-Bus or `systemctl` through a restricted helper)
- Restart policy with back-off to avoid crash loops
- Optional cgroup v2 resource limits for managed apps

> ELMS does **not** replace systemd or implement an init system. It orchestrates existing facilities.

### Module 4: Communication Engine (`shared/proto`, `shared/transport`, `device/server`, `host/client`)

- TCP server and client over non-blocking sockets
- `epoll`-based event loop, edge or level triggered
- Message framing with length prefix, version and checksum
- Per-connection input/output buffers
- Idle timeouts, heartbeats and automatic reconnect with exponential back-off
- Multiple simultaneous controllers
- TLS via OpenSSL (Stage 7)

### Module 5: Diagnostics and Fault Management (`device/core/fault`, `device/core/recovery`, `shared/diag`)

Fault lifecycle implemented as a state machine:

```
DETECTED -> RECORDED -> CLASSIFIED -> NOTIFIED -> RECOVERING -> RESOLVED
                                                       |
                                                       +--> RECOVERY_FAILED
```

| Fault | Severity (default) | Optional recovery |
|---|---|---|
| Ethernet link down | WARNING | Wait / re-check |
| Managed process crashed | ERROR | Restart (with back-off) |
| Memory above threshold | WARNING / CRITICAL | Notify only |
| Storage almost full | CRITICAL | Notify only |
| Required service inactive | ERROR | Restart service |
| Controller connection lost | INFO | Reconnect listener |

Events go to `syslog()` / journald and a local persistent log, and are pushed to connected controllers.

### Module 6: Remote Management Interface (Phase 2)

See [Web Dashboard](#16-web-dashboard-phase-2).

## 7. Communication Protocol

Detailed in `docs/protocol.md`. Summary:

```
 0       1       2       3       4              8
+-------+-------+-------+-------+--------------+
| magic | ver   | type  | flags | payload_len  |
+-------+-------+-------+-------+--------------+
| request_id (u32) | payload (len bytes) | crc32 |
+------------------+---------------------+-------+
```

| Message type | Direction | Purpose |
|---|---|---|
| `HELLO` / `HELLO_ACK` | both | Version and device ID exchange |
| `AUTH` | C -> A | Authenticate controller |
| `GET_SYSINFO` | C -> A | CPU, RAM, disk, uptime |
| `GET_NETWORK` | C -> A | Interfaces and counters |
| `GET_PROCESSES` | C -> A | Process list |
| `GET_SERVICES` | C -> A | Allowlisted service states |
| `SERVICE_ACTION` | C -> A | start / stop / restart (allowlisted) |
| `GET_LOGS` | C -> A | Recent faults and audit entries |
| `EVENT` | A -> C | Asynchronous fault or state change |
| `ERROR` | A -> C | Rejected or failed request |
| `PING` / `PONG` | both | Heartbeat |

Payloads use a compact, documented encoding (JSON initially for easy debugging; binary encoding is a possible later optimization).

## 8. Getting Started

### Requirements

| Software | Purpose |
|---|---|
| GCC (or Clang), Make | Build |
| GDB, strace, ltrace, Valgrind | Debugging |
| Wireshark / tcpdump | Packet analysis |
| OpenSSL dev libraries | TLS (Stage 7) |
| `gcc-aarch64-linux-gnu` | Cross-compilation for Raspberry Pi |
| Buildroot | Custom image (Stage 8) |

```bash
sudo apt update
sudo apt install build-essential gdb strace ltrace valgrind \
    libssl-dev gcc-aarch64-linux-gnu cmake git wireshark
```

### Build (native, for development)

```bash
git clone https://github.com/<your-username>/ELMS.git
cd ELMS
make            # builds libraries, agent and controller
make test       # runs unit tests
```

### Cross-compile for Raspberry Pi 4

```bash
make CROSS_COMPILE=aarch64-linux-gnu- BUILD=build-arm64 device
scp build-arm64/elms-agent build-arm64/elms-helper pi@<pi-ip>:/tmp/
```

### Install the agent as a service (on the Pi)

```bash
sudo install -m 0755 /tmp/elms-agent /usr/local/bin/elms-agent
sudo install -m 0644 device/deploy/systemd/elms-agent.service /etc/systemd/system/
sudo systemctl daemon-reload
sudo systemctl enable --now elms-agent
```

Example `device/deploy/systemd/elms-agent.service`:

```ini
[Unit]
Description=ELMS Agent
After=network-online.target
Wants=network-online.target

[Service]
ExecStart=/usr/local/bin/elms-agent --config /etc/elms/agent.conf
User=elms
Restart=on-failure
RestartSec=2
NoNewPrivileges=yes
ProtectSystem=strict
ProtectHome=yes

[Install]
WantedBy=multi-user.target
```

## 9. Usage (CLI)

```bash
$ elms-cli connect 192.168.1.100
Connected to ELMS Agent
Device ID: RPI-001
Status: ONLINE

$ elms-cli system-info
CPU Usage:       23.5%
RAM Usage:       41.2%
Storage Usage:   36.8%
System Uptime:   12h 34m

$ elms-cli network
Interface: eth0
IP Address: 192.168.1.100
Link Status: UP
RX Traffic:  120.5 MB
TX Traffic:   45.2 MB

$ elms-cli services
elms-agent.service     ACTIVE
ssh.service            ACTIVE
nginx.service          INACTIVE

$ elms-cli service restart nginx.service
$ elms-cli processes
$ elms-cli logs --severity error --since 1h
$ elms-cli watch            # live event stream
```

> The output above is illustrative, not measured device data. Replace with real captures from your Raspberry Pi as the project progresses.

### Command reference

| Command | Description |
|---|---|
| `connect <ip>[:port]` | Connect and authenticate |
| `system-info` | CPU, RAM, storage, uptime, temperature |
| `network` | Interface state and statistics |
| `processes` | Running processes and states |
| `services` | Allowlisted service states |
| `service <start\|stop\|restart> <name>` | Manage an approved service |
| `logs` | Recent faults and audit entries |
| `watch` | Stream live events |
| `disconnect` | Close the session |

### Agent configuration (`/etc/elms/agent.conf`)

```ini
[agent]
device_id = RPI-001
listen_port = 5555
sample_interval_ms = 1000

[thresholds]
cpu_warn = 85
mem_warn = 80
disk_crit = 90

[services]
allow = elms-agent.service, ssh.service, nginx.service

[recovery]
auto_restart = nginx.service
max_restarts = 3
```

## 10. Security Design

Remote management is dangerous by nature, so security is part of the architecture:

1. **TLS-encrypted** communication (OpenSSL)
2. **Mutual authentication** of controller and device (certificates or pre-shared keys)
3. **Role-based access control**: `viewer`, `operator`, `admin`
4. **Allowlisted commands only**: no arbitrary command execution, no remote shell
5. **Privilege separation**: unprivileged `elms-agent` plus a minimal privileged helper reached over a Unix domain socket
6. **Audit log** of every management action with user, time and result
7. **Input validation** on every message: bounds checks, length limits, strict parsing
8. **Hardened service unit** (`NoNewPrivileges`, `ProtectSystem`, and similar)
9. Fuzzing of the protocol parser (see [Testing](#11-testing-and-validation))

Example: a controller may request a restart of `elms-agent.service`, but it can never ask the device to run an arbitrary root command.

## 11. Testing and Validation

| Scenario | Expected result |
|---|---|
| Disconnect Ethernet | Agent detects link failure, raises event |
| Reconnect Ethernet | Agent reports link restoration |
| Kill a monitored process | Crash detected, event sent, optional restart |
| Increase CPU load (`stress-ng`) | CPU utilization rises accordingly |
| Increase memory use | Memory metric tracks the change |
| Stop a selected service | Service state reported as inactive |
| Disconnect controller | Agent keeps running, cleans up connection |
| Reboot Raspberry Pi | Agent starts automatically |
| Send malformed or invalid command | Request rejected safely, agent stays up |
| Multiple simultaneous clients | All served without blocking |
| Unauthorized role issues restart | Request denied and audited |

**Test layers**

- `tests/unit/`: parsers, ring buffer, protocol framing (for example with Unity or Check)
- `tests/integration/`: agent and controller on loopback and on real hardware
- `tests/stress/`: many clients, rapid reconnects, malformed input, long-duration soak runs
- Tooling: Valgrind (memory), AddressSanitizer / UBSan, `strace`, Wireshark, `perf`, AFL++ or libFuzzer for the parser

## 12. Performance Measurements

Fill this table with **real measurements** from your Raspberry Pi:

| Metric | Method | Result |
|---|---|---|
| Agent CPU overhead (idle) | `top` / `pidstat` | TBD |
| Agent RSS memory | `/proc/<pid>/status` | TBD |
| Bandwidth per controller | Wireshark / `iftop` | TBD |
| Max concurrent connections | Stress test | TBD |
| Link-down detection latency | Timestamped event vs. cable pull | TBD |
| Crash-to-recovery time | Kill process, measure restart | TBD |

## 13. Linux Concepts Demonstrated

| Area | Concepts |
|---|---|
| Advanced C | Pointers, structs, function pointers, dynamic memory, modular design, opaque types |
| System calls and I/O | File descriptors, `open/read/write/close`, `stat`, `statvfs`, `fcntl` |
| Virtual filesystems | `procfs`, `sysfs` parsing |
| Processes | `fork`, `execve`, `waitpid`, process states |
| Signals | `sigaction`, `signalfd`, `SIGCHLD` handling |
| Threads | `pthreads`, mutexes, condition variables, worker pool |
| IPC | Pipes, Unix domain sockets, shared memory, eventfd |
| Networking | TCP/IP, sockets, non-blocking I/O, `epoll`, framing |
| Netlink | `NETLINK_ROUTE`, link/address/route messages and events |
| System management | systemd units, journald, `syslog`, watchdog concepts |
| Resource control | cgroups v2 |
| Embedded Linux | Cross-compilation, Buildroot, root filesystem, init systems |
| Debugging | GDB, strace, ltrace, Valgrind, perf, sanitizers |
| Security | TLS, authentication, RBAC, privilege separation |

## 14. Development Roadmap

Planned for roughly **4 months**, built bottom-up so each stage ships something usable.

| Stage | Weeks | Deliverable | Key concepts |
|---|---|---|---|
| 0 | 1-2 | Linux system programming warm-up | syscalls, fds, procfs, sysfs |
| 1 | 3-4 | `libelms_system.a` | `/proc`, `statvfs`, parsing |
| 2 | 5-6 | `libelms_network.a` | Netlink, ioctl, sockets |
| 3 | 7-8 | `libelms_process.a` | fork/exec/wait, signals, systemd |
| 4 | 9-10 | `libelms_comm.a` | TCP, epoll, framing |
| 5 | 11-12 | `elms-agent` + `elms-cli` | Integration, protocol |
| 6 | 13-14 | Reliability and security | TLS, auth, RBAC, recovery, stress tests |
| 7 | 15-16 | Embedded deployment and docs | Cross-compile, Buildroot, demo video |
| 8 | After | Web dashboard | REST, WebSocket, JSON |

### Progress checklist

- [ ] C-based ELMS Agent daemon
- [ ] C-based ELMS Controller CLI
- [ ] System monitoring engine
- [ ] Netlink-based network manager
- [ ] Process and service management module
- [ ] TCP/IP communication engine
- [ ] Diagnostics and fault recovery module
- [ ] Authenticated and encrypted communication
- [ ] systemd service integration
- [ ] Custom Buildroot image
- [ ] Automated test suite
- [ ] Architecture documentation and demonstration video

## 15. Buildroot Embedded Image

Once ELMS runs on Raspberry Pi OS, package it into a minimal image:

```bash
git clone https://github.com/buildroot/buildroot.git
cd buildroot
make BR2_EXTERNAL=../ELMS/buildroot raspberrypi4_64_defconfig
make menuconfig     # enable the elms-agent package
make
```

The image contains the kernel, a minimal root filesystem, `elms-agent`, its config, and the chosen init system (BusyBox init by default, or systemd if you want the service-management features). Document the choice and its trade-offs in `docs/installation.md`.

## 16. Web Dashboard (Phase 2)

Built **after** the CLI and agent are stable. The C backend remains the source of truth.

```
Browser  <-- HTTP/WebSocket -->  Dashboard gateway  <-- ELMS protocol -->  Agents
```

- **Gateway**: small service (C or Python) that speaks the ELMS protocol to agents and exposes a REST + WebSocket API
- **Frontend**: simple HTML/JS dashboard

Planned views: connected devices, device health, CPU/RAM charts, network interface status, process list, recent faults, service status, and permitted actions for authorized users.

Planned REST endpoints:

| Endpoint | Description |
|---|---|
| `GET /api/devices` | List known devices |
| `GET /api/devices/{id}/system` | System metrics |
| `GET /api/devices/{id}/network` | Interface info |
| `GET /api/devices/{id}/faults` | Recent faults |
| `POST /api/devices/{id}/services/{name}/restart` | Restart approved service |

## 17. Design Decisions

| Decision | Reasoning |
|---|---|
| Netlink instead of parsing `ip` output | Structured, faster, event-capable, no shell dependency |
| `epoll` single-threaded core | Low overhead on a resource-constrained board |
| Use systemd rather than reimplementing it | Avoids reinventing init; focuses on orchestration |
| Allowlist instead of remote shell | Limits the damage of compromised credentials |
| Static libraries per module | Independent testing and clear interfaces |
| CLI before web UI | Proves the backend first; UI stays secondary |
| Kernel module optional | Depth exercise without risking core scope |

## 18. Troubleshooting

| Problem | Check |
|---|---|
| Controller cannot connect | Agent running? Port open? `ss -tlnp`, firewall, cable |
| No temperature value | Board may not expose `thermal_zone0`; value reported as unsupported |
| Netlink events missing | Verify multicast groups joined; run with `strace -f` |
| Permission denied on service action | Privileged helper not running or role not allowed |
| Agent not starting on boot | `journalctl -u elms-agent`, check unit file and `enable` |

## 19. Contributing

1. Fork the repository and create a feature branch
2. Follow the coding style in `docs/style.md` (C11, `-Wall -Wextra -Werror`)
3. Add or update tests
4. Run `make test` and Valgrind before opening a pull request

## 20. License

MIT License. See `LICENSE`.

---

### References

- Linux man-pages project
- Linux Kernel documentation (procfs, sysfs, Netlink)
- Buildroot manual
- `man 7 netlink`, `man 7 rtnetlink`, `man 7 epoll`, `man 7 socket`

## Quick Start

<!-- stranger:begin -->
```bash
apt-get update -qq && apt-get install -y -qq build-essential libssl-dev openssl
make -j4
make test
```
<!-- stranger:end -->

## Verification Evidence

| Gate | Claim | Evidence |
| :--- | :--- | :--- |
| G1 | 27/27 unit & fuzz suites pass under ASan + UBSan | `docs/evidence/step-7.10/laptop-test.txt` |
| G3 | 10-seed fuzzing across protocol, JSON, and Section-7 parsers | `docs/evidence/step-7.10/laptop-fuzz.txt` |
| G4 | Loopback mTLS 1.3, RBAC, SIGHUP revocation, and negative exit codes | `docs/evidence/step-7.11/it_loopback.txt`, `docs/evidence/step-7.11/it_negative.txt` |
| G6 | Bidirectional Section-6 CLI compatibility | `docs/evidence/step-7.11/it_compat.txt` |
| G11 | CLI exit codes specification | `docs/cli-exit-codes.md` |
