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

scenario "HW-00" "info, sysinfo, history" hw_info
scenario "HW-04" "dummy0 link down/up"    hw_net
scenario "HW-06" "cron auto-recovery"     hw_svc
scenario "HW-13" "admin diagnostics"      hw_diag
scenario "HW-14" "systemd watchdog"       hw_wdog
scenario "HW-19" "SIGHUP reload"          hw_reload
rsh 'systemd-analyze security elms-agent.service elms-helper.service | grep Overall' | tee -a "$OUT"
exit $FAILED
