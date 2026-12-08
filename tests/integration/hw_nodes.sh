#!/usr/bin/env bash
source "$(dirname "$0")/hw_lib.sh"
hw_info()   { $CLI info >/dev/null && $CLI system-info >/dev/null && $CLI history cpu --last 1m >/dev/null; }
hw_net()    { rsh 'sudo ip link add dummy0 type dummy && sudo ip link set dummy0 up'; sleep 2
              rsh 'sudo ip link set dummy0 down'; wait_state net:dummy0 NOTIFIED 10 || { rsh 'sudo ip link del dummy0' 2>/dev/null; return 1; }
              rsh 'sudo ip link set dummy0 up'; wait_state net:dummy0 RESOLVED 10; local r=$?
              rsh 'sudo ip link del dummy0' 2>/dev/null; return $r; }
hw_svc()    { rsh 'sudo systemctl stop cron'; wait_state svc:cron.service RESOLVED 60; }
hw_diag()   { for d in df uptime free ip-addr ip-route systemd-failed dmesg-tail journal-agent journal-helper; do $CLI run "$d" >/dev/null || return 1; done; }
hw_reload() { rsh 'sudo systemctl reload elms-agent'; sleep 1; $CLI info >/dev/null; }
hw_wdog()   { local b; b=$(rsh 'systemctl show -p NRestarts --value elms-agent'); rsh 'sudo kill -STOP $(systemctl show -p MainPID --value elms-agent)'; sleep 38
              local a; a=$(rsh 'systemctl show -p NRestarts --value elms-agent'); [ "${a:-0}" -gt "${b:-0}" ]; }
for s in "HW-00:info:hw_info" "HW-04:net:hw_net" "HW-06:svc:hw_svc" "HW-13:diag:hw_diag" "HW-14:wdog:hw_wdog" "HW-19:reload:hw_reload"; do
    IFS=: read -r id desc fn <<< "$s"; scenario "$id" "$desc" "$fn"
done
rsh 'systemd-analyze security elms-agent.service elms-helper.service | grep Overall' | tee -a "$OUT"
exit $FAILED
