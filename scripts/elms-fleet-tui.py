#!/usr/bin/env python3
"""elms-fleet-tui - live full-screen monitor for the whole ELMS fleet.

Zero dependencies (python3 + curses). Talks to the agents only through
`elms-cli -j <node> <command>`, so it uses your existing fleet.conf, mTLS
certificates and admin token. It never speaks the wire protocol itself.

Usage:
  elms-fleet-tui                 monitor every node listed in ~/.config/elms/fleet.conf
  elms-fleet-tui node1 node3     monitor only these nodes
  elms-fleet-tui --once          poll once, print a plain table, exit (good for evidence files)

Environment: ELMS_CLI (path to elms-cli), ELMS_FLEET_CONF (path to fleet.conf)
"""
import collections
import configparser
import curses
import json
import locale
import os
import re
import shutil
import subprocess
import sys
import threading
import time
from concurrent.futures import ThreadPoolExecutor, as_completed
from datetime import datetime

CLI = os.environ.get("ELMS_CLI") or shutil.which("elms-cli") or "./build/elms-cli"
FLEET_CONF = os.environ.get("ELMS_FLEET_CONF") or os.path.expanduser("~/.config/elms/fleet.conf")
SPARK = "▁▂▃▄▅▆▇█"
HIST_LEN = 60
WARN_PCT, CRIT_PCT = 65.0, 85.0

# Fault-injection demo actions (VMs only): key -> (label, remote command)
ACTIONS = {
    "c": ("stop cron.service", "sudo systemctl stop cron"),
    "d": ("take dummy0 link DOWN", "sudo ip link set dummy0 down"),
    "u": ("bring dummy0 link UP", "sudo ip link set dummy0 up"),
}


# --------------------------------------------------------------------------
# helpers
# --------------------------------------------------------------------------
def natkey(s):
    return [int(t) if t.isdigit() else t for t in re.split(r"(\d+)", s)]


def num(v, default=0.0):
    return float(v) if isinstance(v, (int, float)) and not isinstance(v, bool) else default


def fmt_uptime(sec):
    sec = int(sec)
    if sec <= 0:
        return "-"
    d, r = divmod(sec, 86400)
    h, r = divmod(r, 3600)
    m, s = divmod(r, 60)
    if d:
        return "%dd %dh" % (d, h)
    if h:
        return "%dh %dm" % (h, m)
    if m:
        return "%dm %ds" % (m, s)
    return "%ds" % s


def fmt_age(sec):
    sec = max(0, int(sec))
    if sec < 60:
        return "%ds" % sec
    if sec < 3600:
        return "%dm" % (sec // 60)
    if sec < 86400:
        return "%dh" % (sec // 3600)
    return "%dd" % (sec // 86400)


def cli_json(node, *args, timeout=8):
    """Run `elms-cli -j node args...` -> (parsed_json | None, error | None)."""
    try:
        r = subprocess.run([CLI, "-t", "3000", "-j", node, *args],
                           capture_output=True, text=True, timeout=timeout)
    except Exception as exc:  # timeout, missing binary...
        return None, str(exc)[:80]
    if r.returncode != 0 or not r.stdout.strip():
        lines = r.stderr.strip().splitlines()
        return None, (lines[-1] if lines else "exit %d" % r.returncode)[:80]
    try:
        return json.loads(r.stdout), None
    except ValueError:
        return None, "bad JSON from agent"


# --------------------------------------------------------------------------
# data model + background poller
# --------------------------------------------------------------------------
class Node:
    def __init__(self, name, host):
        self.name = name
        self.host = host
        self.is_vm = host.startswith("10.200.")      # QEMU bridge network
        self.kind = "QEMU VM" if self.is_vm else "Pi"
        self.online = None                            # None = not polled yet
        self.err = ""
        self.device = self.agent = self.role = ""
        self.cert_days = None
        self.lat = None
        self.cpu = self.mem = 0.0
        self.temp = None
        self.load = None
        self.uptime = 0
        self.disks = []
        self.nets = []
        self.faults = []
        self.active = 0
        self.fault_state = None                       # id -> state (None until baseline)
        self.have_sys = False
        self.cpu_hist = collections.deque(maxlen=HIST_LEN)
        self.mem_hist = collections.deque(maxlen=HIST_LEN)


def load_nodes(names):
    hosts = {}
    cp = configparser.ConfigParser(interpolation=None, strict=False)
    try:
        cp.read(FLEET_CONF)
        for s in cp.sections():
            if s.lower() != "defaults":
                hosts[s] = cp.get(s, "host", fallback="")
    except Exception:
        pass
    if names:
        order = names
    elif hosts:
        order = sorted(hosts, key=natkey)
    else:
        order = ["node%d" % i for i in range(1, 6)]
    return [Node(n, hosts.get(n, "")) for n in order]


class Monitor:
    def __init__(self, nodes):
        self.order = [n.name for n in nodes]
        self.nodes = {n.name: n for n in nodes}
        self.lock = threading.RLock()
        self.events = collections.deque(maxlen=300)
        self.interval = 2.0
        self.paused = False
        self.detail = None            # node whose network info we also poll
        self.polls = 0
        self.last_poll = 0.0
        self.refresh = threading.Event()
        self.stop = threading.Event()
        self.ev("-", "info", "monitoring %d node(s): %s" % (len(nodes), ", ".join(self.order)))

    def ev(self, node, kind, msg):
        with self.lock:
            self.events.appendleft((time.time(), node, kind, msg))

    # ---- one node, one poll cycle (runs in a worker thread) ----
    def fetch(self, name):
        t0 = time.monotonic()
        info, err = cli_json(name, "info")
        lat = (time.monotonic() - t0) * 1000.0
        if info is None:
            return {"ok": False, "err": err or "no reply"}
        sysd, _ = cli_json(name, "system-info")
        flt, _ = cli_json(name, "faults", "--all")
        net = None
        if self.detail == name:
            net, _ = cli_json(name, "network")
        return {"ok": True, "lat": lat, "info": info, "sys": sysd, "flt": flt, "net": net}

    def apply(self, name, res):
        n = self.nodes[name]
        with self.lock:
            was = n.online
            if not res["ok"]:
                n.online = False
                n.err = res["err"]
                if was is not False:
                    self.ev(name, "down", "OFFLINE - %s" % n.err)
                return
            if was is False:
                self.ev(name, "up", "back ONLINE")
            n.online, n.err, n.lat = True, "", res["lat"]
            i = res["info"] if isinstance(res["info"], dict) else {}
            n.device = str(i.get("device_id", n.device))
            n.agent = str(i.get("agent", n.agent))
            n.role = str(i.get("role", n.role))
            cd = i.get("cert_days_left")
            n.cert_days = int(cd) if isinstance(cd, (int, float)) and cd >= 0 else None
            n.uptime = int(num(i.get("uptime_s"), n.uptime))

            s = res["sys"]
            if isinstance(s, dict):
                n.have_sys = True
                n.cpu = num(s.get("cpu_percent"))
                n.mem = num(s.get("mem_percent"))
                t = s.get("temp_c")
                n.temp = float(t) if isinstance(t, (int, float)) and not isinstance(t, bool) else None
                ld = s.get("load")
                n.load = ld if isinstance(ld, list) and len(ld) == 3 else None
                n.uptime = int(num(s.get("uptime_s"), n.uptime))
                n.disks = []
                for d in s.get("disk") or []:
                    if isinstance(d, dict):
                        n.disks.append({"mount": str(d.get("mount", "?")),
                                        "pct": num(d.get("used_percent")),
                                        "used": num(d.get("used_bytes")),
                                        "total": num(d.get("total_bytes"))})
                n.cpu_hist.append(n.cpu)
                n.mem_hist.append(n.mem)

            f = res["flt"]
            if isinstance(f, dict):
                lst = [x for x in (f.get("faults") or []) if isinstance(x, dict)]
                lst.sort(key=lambda x: num(x.get("id")), reverse=True)
                n.faults = lst
                n.active = int(num(f.get("active_count"), sum(1 for x in lst if x.get("state") != "resolved")))
                new = {int(num(x.get("id"))): x for x in lst}
                if n.fault_state is not None:
                    for fid in sorted(new):
                        x = new[fid]
                        st = str(x.get("state", "?"))
                        desc = "%s [%s] %s" % (x.get("key", "?"), x.get("severity", "?"), x.get("detail", ""))
                        old = n.fault_state.get(fid)
                        if old is None:
                            if st == "resolved":
                                self.ev(name, "ok", "FAULT opened and already resolved: " + desc)
                            else:
                                self.ev(name, "fault", "FAULT OPENED  " + desc)
                        elif old != st:
                            if st == "resolved":
                                self.ev(name, "ok", "RESOLVED  " + desc)
                            else:
                                self.ev(name, "fault", "%s -> %s  %s" % (old, st, desc))
                n.fault_state = {k: str(v.get("state", "?")) for k, v in new.items()}
            else:
                n.active = int(num(i.get("faults_active"), n.active))

            nt = res["net"]
            if isinstance(nt, dict):
                n.nets = [x for x in (nt.get("interfaces") or []) if isinstance(x, dict)]

    def run(self):
        with ThreadPoolExecutor(max_workers=max(1, len(self.order))) as ex:
            while not self.stop.is_set():
                t0 = time.monotonic()
                if not self.paused or self.polls == 0 or self.refresh.is_set():
                    futs = {ex.submit(self.fetch, nm): nm for nm in self.order}
                    for f in as_completed(futs):
                        try:
                            self.apply(futs[f], f.result())
                        except Exception as exc:  # never kill the poller
                            self.ev(futs[f], "down", "poll error: %s" % exc)
                    self.polls += 1
                    self.last_poll = time.time()
                wait = max(0.2, self.interval - (time.monotonic() - t0))
                self.refresh.wait(wait)
                self.refresh.clear()

    # ---- fault injection (VMs only) ----
    def inject(self, name, label, remote):
        def work():
            self.ev(name, "action", "ACTION  %s ..." % label)
            try:
                r = subprocess.run(["ssh", "-n", "-o", "BatchMode=yes", "-o", "ConnectTimeout=5", name, remote],
                                   capture_output=True, text=True, timeout=20)
                if r.returncode == 0:
                    self.ev(name, "action", "ACTION  %s - done" % label)
                else:
                    tail = (r.stderr.strip().splitlines() or ["exit %d" % r.returncode])[-1][:60]
                    self.ev(name, "down", "ACTION failed: " + tail)
            except Exception as exc:
                self.ev(name, "down", "ACTION failed: %s" % str(exc)[:60])
            self.refresh.set()
        threading.Thread(target=work, daemon=True).start()


# --------------------------------------------------------------------------
# drawing
# --------------------------------------------------------------------------
C = {}


def init_colors():
    curses.start_color()
    try:
        curses.use_default_colors()
        bg = -1
    except curses.error:
        bg = curses.COLOR_BLACK
    pairs = [(1, curses.COLOR_CYAN), (2, curses.COLOR_GREEN), (3, curses.COLOR_YELLOW),
             (4, curses.COLOR_RED), (5, curses.COLOR_WHITE), (6, curses.COLOR_BLUE),
             (7, curses.COLOR_MAGENTA)]
    for i, fg in pairs:
        curses.init_pair(i, fg, bg)
    C.update(cyan=curses.color_pair(1), ok=curses.color_pair(2), warn=curses.color_pair(3),
             crit=curses.color_pair(4), white=curses.color_pair(5),
             dim=curses.color_pair(6) | curses.A_DIM, mag=curses.color_pair(7),
             bold=curses.A_BOLD)


def put(win, y, x, text, attr=0):
    h, w = win.getmaxyx()
    if y < 0 or y >= h or x < 0 or x >= w:
        return
    text = text[: w - x]
    try:
        win.addstr(y, x, text, attr)
    except curses.error:
        pass  # writing the bottom-right cell raises, the text is still drawn


def put_segs(win, y, x, segs):
    for text, attr in segs:
        put(win, y, x, text, attr)
        x += len(text)
    return x


def box(win, y, x, h, w, title="", attr=None, title_attr=None):
    attr = C["cyan"] if attr is None else attr
    if h < 3 or w < 6:
        return
    put(win, y, x, "┌" + "─" * (w - 2) + "┐", attr)
    for r in range(1, h - 1):
        put(win, y + r, x, "│", attr)
        put(win, y + r, x + w - 1, "│", attr)
    put(win, y + h - 1, x, "└" + "─" * (w - 2) + "┘", attr)
    if title and len(title) + 4 < w:
        put(win, y, x + 2, " %s " % title, title_attr if title_attr is not None else C["white"] | C["bold"])


def pct_attr(p):
    return C["crit"] if p >= CRIT_PCT else C["warn"] if p >= WARN_PCT else C["ok"]


def bar_segs(p, width):
    p = max(0.0, min(100.0, p))
    filled = int(round(p / 100.0 * width))
    return [("█" * filled, pct_attr(p) | C["bold"]), ("░" * (width - filled), C["dim"])]


def spark(vals, width, pad=True):
    v = list(vals)[-width:]
    s = "".join(SPARK[min(7, int(max(0.0, min(100.0, x)) / 100.0 * 8))] for x in v)
    return s.rjust(width) if pad else s


def fault_attr(f):
    st = str(f.get("state", ""))
    sev = str(f.get("severity", ""))
    if st == "resolved":
        return C["ok"]
    if st == "recovery_failed" or sev in ("critical", "error"):
        return C["crit"] | C["bold"]
    return C["warn"]


def ev_attr(kind):
    return {"ok": C["ok"], "up": C["ok"], "fault": C["warn"], "down": C["crit"] | C["bold"],
            "action": C["cyan"], "info": C["dim"]}.get(kind, C["white"])


def root_pct(n):
    return max((d["pct"] for d in n.disks), default=0.0)


# ---- overview table ----
COLW = {"node": 7, "device": 7, "status": 9, "type": 7, "lat": 7, "cpu": 15, "spark": 12,
        "ram": 5, "disk": 5, "temp": 5, "up": 8, "faults": 7, "cert": 5}
COLT = {"node": "NODE", "device": "DEVICE", "status": "STATUS", "type": "TYPE", "lat": "RTT",
        "cpu": "CPU", "spark": "CPU 60s", "ram": "RAM", "disk": "DISK", "temp": "TEMP",
        "up": "UPTIME", "faults": "FAULTS", "cert": "CERT"}


def columns_for(w):
    cols = ["node", "device", "status"]
    if w >= 108:
        cols += ["type", "lat"]
    cols.append("cpu")
    if w >= 124:
        cols.append("spark")
    cols += ["ram", "disk"]
    if w >= 108:
        cols.append("temp")
    cols += ["up", "faults"]
    if w >= 108:
        cols.append("cert")
    return cols


def cell(n, key):
    on = n.online is True
    dash = [("-", C["dim"])]
    if key == "node":
        return [(n.name, C["white"] | C["bold"])]
    if key == "device":
        return [(n.device or "-", C["white"])]
    if key == "status":
        if n.online is True:
            return [("● ONLINE", C["ok"] | C["bold"])]
        if n.online is False:
            return [("● OFFLINE", C["crit"] | C["bold"])]
        return [("○ polling", C["dim"])]
    if key == "type":
        return [(n.kind, C["mag"])]
    if key == "lat":
        return [("%.0f ms" % n.lat, pct_attr(min(100.0, n.lat / 10.0)))] if on and n.lat is not None else dash
    if not on or not n.have_sys and key in ("cpu", "spark", "ram", "disk", "temp"):
        return dash
    if key == "cpu":
        return bar_segs(n.cpu, 8) + [(" %5.1f%%" % n.cpu, pct_attr(n.cpu))]
    if key == "spark":
        return [(spark(n.cpu_hist, 12), C["cyan"])]
    if key == "ram":
        return [("%3.0f%%" % n.mem, pct_attr(n.mem))]
    if key == "disk":
        p = root_pct(n)
        return [("%3.0f%%" % p, pct_attr(p))]
    if key == "temp":
        return [("%.0fC" % n.temp, pct_attr(n.temp)) if n.temp is not None else ("n/a", C["dim"])]
    if key == "up":
        return [(fmt_uptime(n.uptime), C["white"])]
    if key == "faults":
        if not on:
            return dash
        return [("▲ %d" % n.active, C["crit"] | C["bold"])] if n.active else [("✓ 0", C["ok"])]
    if key == "cert":
        if n.cert_days is None:
            return dash
        return [("%dd" % n.cert_days, C["crit"] if n.cert_days < 30 else C["ok"] if n.cert_days > 90 else C["warn"])]
    return dash


def draw_header(win, mon, w):
    nodes = [mon.nodes[k] for k in mon.order]
    online = [n for n in nodes if n.online]
    total_active = sum(n.active for n in nodes if n.online)
    cpus = [n.cpu for n in online if n.have_sys]
    mems = [n.mem for n in online if n.have_sys]
    lats = [n.lat for n in online if n.lat is not None]
    box(win, 0, 0, 3, w, "ELMS FLEET MONITOR")
    clock = datetime.now().strftime("%H:%M:%S")
    put(win, 0, w - len(clock) - 3, " %s " % clock, C["cyan"])
    all_up = len(online) == len(nodes)
    state = "PAUSED" if mon.paused else "poll %.1fs" % mon.interval
    limit = w - len(state) - 6
    parts = [[("● %d/%d online" % (len(online), len(nodes)), (C["ok"] if all_up else C["crit"]) | C["bold"])],
             [("  │  ", C["dim"]), ("faults: %d active" % total_active,
                                    (C["crit"] if total_active else C["ok"]) | C["bold"])]]
    if cpus:
        parts.append([("  │  ", C["dim"]), ("avg CPU %.0f%%  avg RAM %.0f%%" % (sum(cpus) / len(cpus), sum(mems) / len(mems)), C["white"])])
    if lats:
        parts.append([("  │  ", C["dim"]), ("avg RTT %.0f ms" % (sum(lats) / len(lats)), C["white"])])
    x = 2
    for seg in parts:
        if x + sum(len(t) for t, _ in seg) <= limit:
            x = put_segs(win, 1, x, seg)
    put(win, 1, max(x + 2, w - len(state) - 3), state, C["warn"] if mon.paused else C["cyan"])


def draw_overview(win, mon, sel, h, w):
    cols = columns_for(w)
    nn = len(mon.order)
    th = nn + 4
    box(win, 3, 0, th, w, "NODES")
    x0 = 4
    x = x0
    for c in cols:
        put(win, 4, x, COLT[c], C["cyan"] | C["bold"])
        x += COLW[c] + 1
    put(win, 5, 2, "─" * (w - 4), C["dim"])
    for i, name in enumerate(mon.order):
        n = mon.nodes[name]
        y = 6 + i
        if i == sel:
            put(win, y, 2, "▶", C["warn"] | C["bold"])
        x = x0
        for c in cols:
            segs = cell(n, c)
            put_segs(win, y, x, segs)
            x += COLW[c] + 1
    # events
    ey = 3 + th
    eh = h - ey - 1
    if eh >= 4:
        box(win, ey, 0, eh, w, "LIVE EVENTS (state changes seen by this monitor)")
        for i, (ts, node, kind, msg) in enumerate(list(mon.events)[: eh - 2]):
            y = ey + 1 + i
            put(win, y, 2, time.strftime("%H:%M:%S", time.localtime(ts)), C["dim"])
            put(win, y, 11, "%-6s" % node, C["white"] | C["bold"])
            put(win, y, 18, msg[: w - 21], ev_attr(kind))
    # selected-node hint
    return


def draw_detail(win, mon, sel, h, w):
    n = mon.nodes[mon.order[sel]]
    box(win, 3, 0, 3, w, "NODE DETAIL: %s  (%d/%d)" % (n.name.upper(), sel + 1, len(mon.order)))
    st = cell(n, "status")
    x = put_segs(win, 4, 2, st)
    info = "  │ %s │ %s │ agent v%s │ role %s" % (n.device or "-", n.host or "-", n.agent or "?", n.role or "?")
    if n.lat is not None and n.online:
        info += " │ RTT %.0f ms" % n.lat
    if n.cert_days is not None:
        info += " │ cert %dd" % n.cert_days
    put(win, 4, x, info[: w - x - 2], C["white"])
    if n.online is False:
        put(win, 7, 2, "Node unreachable: %s" % n.err, C["crit"] | C["bold"])
        put(win, 8, 2, "(auto-recovery or a restart will bring it back; this screen keeps polling)", C["dim"])
        return
    iw = w - 4
    # resources
    rh = 5 + max(1, min(3, len(n.disks)))
    box(win, 6, 0, rh, w, "RESOURCES  (last %d samples)" % HIST_LEN)
    bw = max(10, min(40, iw - 40))
    y = 7
    for label, val, hist in (("CPU", n.cpu, n.cpu_hist), ("RAM", n.mem, n.mem_hist)):
        xx = put_segs(win, y, 2, [("%-5s" % label, C["white"] | C["bold"])] + bar_segs(val, bw) +
                      [(" %5.1f%%  " % val, pct_attr(val) | C["bold"])])
        put(win, y, xx, spark(hist, min(HIST_LEN, max(10, w - xx - 3)), pad=False), C["cyan"])
        y += 1
    for d in n.disks[:3]:
        gb = 1073741824.0
        put_segs(win, y, 2, [("%-5s" % ("DISK"), C["white"] | C["bold"])] + bar_segs(d["pct"], bw) +
                 [(" %5.1f%%  " % d["pct"], pct_attr(d["pct"]) | C["bold"]),
                  ("%s  %.1f of %.1f GB" % (d["mount"], d["used"] / gb, d["total"] / gb), C["dim"])])
        y += 1
    if not n.disks:
        put(win, y, 2, "DISK  n/a", C["dim"])
        y += 1
    temp = ("%.1f C" % n.temp) if n.temp is not None else "unsupported (VM / no sensor)"
    load = ("%.2f %.2f %.2f" % tuple(num(v) for v in n.load)) if n.load else "-"
    put(win, y, 2, ("Temp: %s   │   Load: %s   │   Uptime: %s" % (temp, load, fmt_uptime(n.uptime)))[: w - 4], C["white"])
    y = 6 + rh
    # network
    if h >= 30:
        nh = 3 + max(1, min(4, len(n.nets)))
        box(win, y, 0, nh, w, "NETWORK INTERFACES")
        put(win, y + 1, 2, "%-10s %-9s %-16s %-17s %9s %9s" % ("NAME", "LINK", "IPV4", "MAC", "RX MB", "TX MB"),
            C["cyan"] | C["bold"])
        for i, itf in enumerate(n.nets[:4]):
            up = itf.get("up")
            running = itf.get("running")
            link, attr = (("down", C["crit"] | C["bold"]) if not up else
                          ("up", C["ok"]) if running else ("no-link", C["warn"]))
            yy = y + 2 + i
            put(win, yy, 2, "%-10s" % str(itf.get("name", "?"))[:10], C["white"])
            put(win, yy, 13, "%-9s" % link, attr)
            put(win, yy, 23, "%-16s %-17s %9.2f %9.2f" % (str(itf.get("ipv4", ""))[:16], str(itf.get("mac", ""))[:17],
                                                          num(itf.get("rx_bytes")) / 1048576.0,
                                                          num(itf.get("tx_bytes")) / 1048576.0), C["white"])
        if not n.nets:
            put(win, y + 2, 2, "(loading...)", C["dim"])
        y += nh
    # faults
    fh = h - y - 1
    if fh >= 4:
        title = "FAULTS  active: %d   history: %d" % (n.active, len(n.faults))
        box(win, y, 0, fh, w, title, C["cyan"], (C["crit"] if n.active else C["ok"]) | C["bold"])
        put(win, y + 1, 2, "%-4s %-16s %-9s %-24s %-6s %-5s %s" % ("ID", "STATE", "SEV", "KEY", "AGE", "CNT", "DETAIL"),
            C["cyan"] | C["bold"])
        now = time.time()
        if not n.faults:
            put(win, y + 2, 2, "✓ no faults recorded - all subsystems nominal", C["ok"])
        for i, f in enumerate(n.faults[: fh - 3]):
            ts = num(f.get("opened_ts"))
            age = fmt_age(now - ts) if ts else "-"
            line = "%-4s %-16s %-9s %-24s %-6s %-5s %s" % (
                f.get("id", "-"), str(f.get("state", "?"))[:16], str(f.get("severity", "?"))[:9],
                str(f.get("key", "?"))[:24], age, f.get("count", "-"), f.get("detail", ""))
            put(win, y + 2 + i, 2, line[: w - 4], fault_attr(f))


HELP = [
    "ELMS FLEET MONITOR - what you are looking at",
    "",
    "OVERVIEW   one row per node, refreshed in the background (poll rate with +/-)",
    "  STATUS   ONLINE = mTLS handshake + token accepted;  OFFLINE = no answer",
    "  RTT      time for one full request (process start + TLS + reply)",
    "  CPU/RAM/DISK  coloured: green < 65%, yellow 65-85%, red >= 85%",
    "  CPU 60s  sparkline of the last 60 samples (built locally by this monitor)",
    "  FAULTS   active faults (▲ red) or ✓ 0     CERT  days until agent cert expires",
    "LIVE EVENTS   written when something CHANGES between two polls: a node goes",
    "           offline/online, a fault opens, changes state or resolves, or you inject",
    "DETAIL (Enter)   gauges + 60-sample sparklines, load, temperature, disks,",
    "           network link state (dummy0!) and the full fault history of one node",
    "DEMO FAULT INJECTION (QEMU VMs only, asks for confirmation, node1 is protected)",
    "  c  stop cron.service  -> agent notices, auto-restarts it, fault resolves",
    "  d  dummy0 link DOWN   -> net:dummy0 fault;   u  link UP -> fault resolves",
    "KEYS   ↑/↓ or j/k select   Enter/→ detail   ←/Esc/b back   1-9 jump to node",
    "       r poll now   p pause   +/- poll rate   h help   q quit",
    "",
    "press any key to close",
]


def draw_help(win, h, w):
    bw = min(w - 2, 92)
    bh = min(h - 2, len(HELP) + 2)
    x0, y0 = (w - bw) // 2, max(0, (h - bh) // 2)
    for r in range(bh):
        put(win, y0 + r, x0, " " * bw, 0)
    box(win, y0, x0, bh, bw, "HELP", C["warn"], C["warn"] | C["bold"])
    for i, line in enumerate(HELP[: bh - 2]):
        attr = C["white"] | C["bold"] if i == 0 else (C["dim"] if line.startswith("press") else C["white"])
        put(win, y0 + 1 + i, x0 + 2, line[: bw - 4], attr)


def footer_text(view, w=200):
    if w < 100:
        return " ↑↓ select  ⏎ detail  c/d/u inject  r poll  p pause  +/- rate  h help  q quit" if view == "overview" \
            else " ↑↓ node  Esc back  c/d/u inject  r poll  p pause  +/- rate  h help  q quit"
    if view == "detail":
        return " ↑/↓ other node   ←/Esc back   c/d/u inject fault (VM)   r poll   p pause   +/- rate   h help   q quit"
    return " ↑/↓ select   ⏎ details   c/d/u inject fault (VM)   r poll   p pause   +/- rate   h help   q quit"


def ui(stdscr, mon, start_sel):
    locale.setlocale(locale.LC_ALL, "")
    curses.curs_set(0)
    init_colors()
    stdscr.timeout(100)
    sel, view, show_help = start_sel, "overview", False
    pending = None      # (key, node)
    flash = ("", 0.0)
    while True:
        h, w = stdscr.getmaxyx()
        stdscr.erase()
        if h < 22 or w < 80:
            put(stdscr, 0, 0, "Terminal too small: need at least 80x22 (now %dx%d). q quits." % (w, h), C["warn"])
        else:
            mon.detail = mon.order[sel] if view == "detail" else None
            with mon.lock:
                draw_header(stdscr, mon, w)
                if view == "overview":
                    draw_overview(stdscr, mon, sel, h, w)
                else:
                    draw_detail(stdscr, mon, sel, h, w)
            if show_help:
                draw_help(stdscr, h, w)
            if pending:
                key, nm = pending
                msg = " ⚠  %s on %s (via ssh)?   [y] confirm   [any other key] cancel " % (ACTIONS[key][0], nm)
                put(stdscr, h - 1, 0, msg.ljust(w - 1), C["crit"] | C["bold"] | curses.A_REVERSE)
            elif time.time() < flash[1]:
                put(stdscr, h - 1, 0, (" " + flash[0]).ljust(w - 1), C["warn"] | C["bold"])
            else:
                put(stdscr, h - 1, 0, footer_text(view, w)[: w - 1], C["cyan"])
        stdscr.refresh()

        ch = stdscr.getch()
        if ch == -1:
            continue
        if show_help:
            show_help = False
            continue
        if pending:
            key, nm = pending
            pending = None
            if ch in (ord("y"), ord("Y")):
                mon.inject(nm, ACTIONS[key][0], ACTIONS[key][1])
            continue
        if ch in (ord("q"), ord("Q")):
            return
        elif ch in (curses.KEY_UP, ord("k")):
            sel = (sel - 1) % len(mon.order)
        elif ch in (curses.KEY_DOWN, ord("j"), 9):
            sel = (sel + 1) % len(mon.order)
        elif ord("1") <= ch <= ord("9") and ch - ord("1") < len(mon.order):
            sel = ch - ord("1")
        elif ch in (10, 13, curses.KEY_ENTER, curses.KEY_RIGHT) and view == "overview":
            view = "detail"
        elif ch in (curses.KEY_LEFT, 27, ord("b"), ord("B")) and view == "detail":
            view = "overview"
        elif ch in (ord("r"), ord("R")):
            mon.refresh.set()
        elif ch in (ord("p"), ord("P")):
            mon.paused = not mon.paused
        elif ch in (ord("+"), ord("=")):
            mon.interval = max(0.5, round(mon.interval - 0.5, 1))
        elif ch in (ord("-"), ord("_")):
            mon.interval = min(30.0, round(mon.interval + 0.5, 1))
        elif ch in (ord("h"), ord("H"), ord("?")):
            show_help = True
        elif 0 <= ch < 256 and chr(ch) in ACTIONS:
            key = chr(ch)
            nd = mon.nodes[mon.order[sel]]
            if not nd.is_vm:
                flash = ("%s is a physical Pi - fault injection is only allowed on the QEMU VMs" % nd.name, time.time() + 4)
            elif nd.online is not True:
                flash = ("%s is offline - nothing to inject" % nd.name, time.time() + 3)
            else:
                pending = (key, nd.name)


def once(mon):
    with ThreadPoolExecutor(max_workers=len(mon.order)) as ex:
        futs = {ex.submit(mon.fetch, nm): nm for nm in mon.order}
        for f in as_completed(futs):
            mon.apply(futs[f], f.result())
    print("ELMS fleet  %s" % datetime.now().isoformat(timespec="seconds"))
    print("%-7s %-8s %-8s %-8s %-6s %-6s %-6s %-6s %-9s %s" %
          ("NODE", "DEVICE", "STATUS", "TYPE", "RTT", "CPU", "RAM", "DISK", "UPTIME", "FAULTS"))
    bad = 0
    for nm in mon.order:
        n = mon.nodes[nm]
        if n.online:
            print("%-7s %-8s %-8s %-8s %-6s %-6s %-6s %-6s %-9s %s" % (
                n.name, n.device, "ONLINE", n.kind, "%.0fms" % n.lat, "%.1f%%" % n.cpu, "%.0f%%" % n.mem,
                "%.0f%%" % root_pct(n), fmt_uptime(n.uptime), n.active))
            for f in n.faults:
                if f.get("state") != "resolved":
                    print("          ! %s [%s] %s - %s" % (f.get("key"), f.get("severity"), f.get("state"), f.get("detail")))
        else:
            bad += 1
            print("%-7s %-8s %-8s %-8s %s" % (n.name, "-", "OFFLINE", n.kind, n.err))
    return 0 if bad == 0 else 1


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    if "--help" in sys.argv or "-h" in sys.argv:
        print(__doc__)
        return 0
    nodes = load_nodes(args)
    mon = Monitor(nodes)
    if "--once" in sys.argv:
        return once(mon)
    os.environ.setdefault("ESCDELAY", "25")
    t = threading.Thread(target=mon.run, daemon=True)
    t.start()
    try:
        curses.wrapper(ui, mon, 0)
    finally:
        mon.stop.set()
        mon.refresh.set()
    return 0


if __name__ == "__main__":
    sys.exit(main())
