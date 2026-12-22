#!/bin/sh
# steam-restarts.sh N (as root on the headset, SteamVR running): N Steam restarts in a row, each once its VR page is up: seconds until the page, and does the VR stack live?
v=$(pgrep -x vrcompositor); s=$(pgrep -x vrserver); m=$(pgrep -x monado-service); c0=$(dmesg | grep -c q1-core)
page() { curl -s -m 2 http://127.0.0.1:8080/json | grep -q 'gamepadui.bar ('; }
for n in $(seq $1); do
	t=$(date +%s)
	sh /root/q1restart.sh main "Steam restarts in a row, $n" systemctl restart steam; sleep 5
	i=0; until page || [ $i -gt 90 ]; do sleep 1; i=$((i+1)); done; a=$(( $(date +%s) - t )); sleep 8
	J=$(journalctl --since "@$t" --no-pager -o cat); c1=$(dmesg | grep -c q1-core)
	echo "$n $(date +%T) page after ${a}s | fd fails $(echo "$J" | grep -c 'Failed to create a new FD') tracking stops $(echo "$J" | grep -c 'tracking stopped') fps min $(echo "$J" | grep -o 'frames received [0-9.]*' | awk '{print $3}' | sort -n | head -1) cores $((c1-c0)) $([ "$(pgrep -x vrcompositor)" = "$v" ] || echo VRCOMPOSITOR) $([ "$(pgrep -x vrserver)" = "$s" ] || echo VRSERVER) $([ "$(pgrep -x monado-service)" = "$m" ] || echo MONADO) avail $(awk '/MemAv/{print int($2/1024)}' /proc/meminfo) MB"
	v=$(pgrep -x vrcompositor); s=$(pgrep -x vrserver); c0=$c1
done
