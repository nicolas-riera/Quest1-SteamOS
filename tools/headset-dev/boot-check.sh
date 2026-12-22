#!/bin/sh
# boot-check.sh (as root on the headset): after a boot, once Steam's VR page is there (150 s at most): what came up, what restarted, what failed
i=0; until curl -s -m 2 http://127.0.0.1:8080/json 2>/dev/null | grep -q 'gamepadui.bar (' || [ $i -gt 150 ]; do sleep 1; i=$((i+1)); done
echo "VR page at $(cut -d' ' -f1 /proc/uptime) s"; sleep 25
for u in steam quest1-steamvr quest1-frame-dashboard monado android-trackingservice android-q1trackd android-sensors-hal; do echo -n "$u $(systemctl is-active $u)/$(systemctl show $u -p NRestarts --value) "; done; echo
echo "failed: $(systemctl --failed --no-legend --plain | awk '{print $1}' | tr '\n' ' ')"
echo "camera timeouts $(journalctl -b -o cat --no-pager | grep -c 'power: SLEEP') tracking stops $(journalctl -b -o cat --no-pager | grep -c 'tracking stopped') cores $(dmesg | grep -c 'q1-core')"
V=$(pgrep -x vrserver); echo "steamhold $(grep -c steamhold /proc/$V/maps) texhold $(grep -c texhold /proc/$(pgrep -x vrcompositor)/maps) $(cat /proc/$V/autogroup)"
echo "wifi $(nmcli -t -f DEVICE,STATE device | grep wlan0) sink $(runuser -u steamos -- env XDG_RUNTIME_DIR=/run/user/1000 wpctl get-volume @DEFAULT_AUDIO_SINK@) q1trackd: $(journalctl -b -u android-q1trackd -o cat --no-pager | grep 'samples valid' | tail -1 | cut -c1-80)"
echo "avail $(awk '/MemAv/{print int($2/1024)}' /proc/meminfo) MB battery $(cat /sys/class/power_supply/battery/capacity) prox-ignored $(tr '\0' '\n' < /proc/$(pgrep -x monado-service)/environ | grep -c IGNORE_PROX)"
