#!/usr/bin/env bash
# elms-lab - one command to run the whole ELMS lab on your laptop.
#
#   elms-lab up            create bridge, start node2..node5 (existing disks), check node1 (real Pi)
#   elms-lab status        show every node: VM running? agent answering?
#   elms-lab grid          open/close the 2x2 Terminator window (node2..node5)
#   elms-lab tui           run the fleet TUI (the ELMS "host" screen)
#   elms-lab all           up + grid + tui
#   elms-lab down          gracefully power off node2..node5 and remove the bridge
#   elms-lab set-node1 IP  node1 got a new Wi-Fi address: update ssh config + fleet.conf
#
# IMPORTANT: this NEVER deletes VM disks. (boot-vms.sh does: it is first-time setup only.)
set -uo pipefail

ROOT="$HOME/elms-arm64-vms"
VMS="2 3 4 5"
BR="br-elms"
BR_ADDR="10.200.0.1/24"
FLEET_CONF="${ELMS_FLEET_CONF:-$HOME/.config/elms/fleet.conf}"
SSH_OPTS="-o BatchMode=yes -o ConnectTimeout=3 -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o LogLevel=ERROR"

say()  { printf '\033[1;36m==>\033[0m %s\n' "$*"; }
ok()   { printf '  \033[1;32mOK\033[0m   %s\n' "$*"; }
bad()  { printf '  \033[1;31mFAIL\033[0m %s\n' "$*"; }

vm_running() {
    local pf="$ROOT/node$1/qemu.pid"
    [ -f "$pf" ] && kill -0 "$(cat "$pf" 2>/dev/null)" 2>/dev/null
}

net_up() {
    say "Virtual network ($BR $BR_ADDR)"
    if ! ip link show "$BR" >/dev/null 2>&1; then
        sudo ip link add name "$BR" type bridge || return 1
        sudo ip link set "$BR" type bridge forward_delay 0
        sudo ip addr add "$BR_ADDR" dev "$BR"
    fi
    sudo ip link set "$BR" up
    sudo sysctl -w net.ipv4.ip_forward=1 >/dev/null
    sudo iptables -t nat -C POSTROUTING -s 10.200.0.0/24 ! -d 10.200.0.0/24 -j MASQUERADE 2>/dev/null ||
        sudo iptables -t nat -A POSTROUTING -s 10.200.0.0/24 ! -d 10.200.0.0/24 -j MASQUERADE
    ip -br addr show "$BR"
}

vm_start() {
    local i="$1" D="$ROOT/node$1" MAC
    MAC=$(printf '52:54:00:12:34:%02x' "$i")
    if [ ! -f "$D/disk.qcow2" ] || [ ! -f "$D/seed.iso" ]; then
        bad "node$i has no disk. First-time setup needed: run ~/elms-arm64-vms/boot-vms.sh once, then host/scripts/deploy-elms-vms.sh"
        return 1
    fi
    if vm_running "$i"; then ok "node$i already running"; return 0; fi
    sudo ip link del "tap-pi$i" 2>/dev/null || true
    sudo ip tuntap add dev "tap-pi$i" mode tap user "$USER" || return 1
    sudo ip link set "tap-pi$i" master "$BR"
    sudo ip link set "tap-pi$i" up
    qemu-system-aarch64 -M virt -cpu cortex-a72 -smp 1 -m 1024 \
        -bios /usr/share/qemu-efi-aarch64/QEMU_EFI.fd \
        -drive if=virtio,file="$D/disk.qcow2",format=qcow2 \
        -drive if=virtio,file="$D/seed.iso",format=raw \
        -netdev tap,id=net0,ifname="tap-pi$i",script=no,downscript=no \
        -device virtio-net-pci,netdev=net0,mac="$MAC" \
        -display none -serial file:"$D/console.log" \
        -daemonize -pidfile "$D/qemu.pid" && ok "node$i started (10.200.0.$i)"
}

wait_ssh() {
    local n="$1" t=0
    until ssh $SSH_OPTS "$n" true 2>/dev/null; do
        t=$((t + 5))
        [ "$t" -ge 180 ] && { bad "$n: ssh not up after 180 s (see $ROOT/$n/console.log)"; return 1; }
        sleep 5
    done
    ok "$n ssh is up"
}

node1_ip() {
    awk '/^\[node1\]/{f=1;next} /^\[/{f=0} f && /^host[ \t]*=/{gsub(/^host[ \t]*=[ \t]*/,"");print;exit}' "$FLEET_CONF" 2>/dev/null
}

node1_check() {
    local ip
    ip=$(node1_ip)
    say "node1 (real Raspberry Pi) ${ip:+at $ip}"
    if [ -z "$ip" ]; then bad "no [node1] host in $FLEET_CONF"; return 1; fi
    if ping -c1 -W2 "$ip" >/dev/null 2>&1; then
        ok "node1 reachable"
    else
        bad "node1 NOT reachable. Power the Pi, join it to the SAME Wi-Fi/hotspot as this laptop, then:"
        echo "       nmap -sn 10.117.255.0/24        # or: arp -a     -> find the Pi's address"
        echo "       elms-lab set-node1 <new-ip>     # only if the address changed"
        return 1
    fi
}

cmd_up() {
    net_up || { bad "bridge failed"; return 1; }
    say "Starting VMs node2..node5"
    for i in $VMS; do vm_start "$i"; done
    say "Waiting for ssh (first boot after power-on takes about 1-2 min)"
    for i in $VMS; do wait_ssh "node$i"; done
    node1_check || true
    cmd_status
}

cmd_status() {
    say "Fleet status"
    local i n out
    for i in $VMS; do
        n="node$i"
        if vm_running "$i"; then ok "$n VM running"; else bad "$n VM not running"; fi
    done
    for n in node1 node2 node3 node4 node5; do
        if out=$(elms-cli "$n" info 2>&1 | head -n 3); then
            printf '  %-6s %s\n' "$n" "$(echo "$out" | tr '\n' ' ' | cut -c1-90)"
        else
            printf '  %-6s agent not answering\n' "$n"
        fi
    done
}

cmd_down() {
    say "Powering off node2..node5"
    local i n t
    for i in $VMS; do
        n="node$i"
        if vm_running "$i"; then
            ssh $SSH_OPTS "$n" 'sudo poweroff' 2>/dev/null || true
        fi
    done
    for i in $VMS; do
        t=0
        while vm_running "$i" && [ "$t" -lt 30 ]; do sleep 1; t=$((t + 1)); done
        if vm_running "$i"; then
            kill "$(cat "$ROOT/node$i/qemu.pid")" 2>/dev/null || true
            ok "node$i force-stopped"
        else
            ok "node$i off"
        fi
        sudo ip link del "tap-pi$i" 2>/dev/null || true
    done
    sudo ip link del "$BR" 2>/dev/null || true
    say "Done. The real Pi (node1) is separate: shut it down with:  ssh node1 'sudo poweroff'"
}

cmd_grid() {
    if [ -x "$ROOT/toggle-vms-grid.sh" ]; then "$ROOT/toggle-vms-grid.sh"; else bad "$ROOT/toggle-vms-grid.sh missing"; fi
}

cmd_tui() {
    exec elms-fleet-tui "$@"
}

cmd_set_node1() {
    local ip="${1:-}"
    [[ "$ip" =~ ^[0-9]+\.[0-9]+\.[0-9]+\.[0-9]+$ ]] || { bad "usage: elms-lab set-node1 <ip>"; return 1; }
    sed -i "/^Host node1\$/,/^Host /{s/^\([[:space:]]*HostName\).*/\1 $ip/}" "$HOME/.ssh/config"
    sed -i "/^\[node1\]/,/^\[/{s/^host *=.*/host = $ip/}" "$FLEET_CONF"
    ok "node1 is now $ip in ~/.ssh/config and $FLEET_CONF"
    echo "     If elms-cli node1 info then fails with a certificate error, the Pi's cert was issued for the old IP."
    echo "     Regenerate it on the Pi (gen-certs.sh with the new IP) and restart elms-agent."
}

case "${1:-}" in
    up)         cmd_up ;;
    status)     cmd_status ;;
    down)       cmd_down ;;
    grid)       cmd_grid ;;
    tui)        shift; cmd_tui "$@" ;;
    all)        cmd_up; cmd_grid; cmd_tui ;;
    set-node1)  shift; cmd_set_node1 "$@" ;;
    *)          sed -n '2,12p' "$0" | sed 's/^# \{0,1\}//' ;;
esac
