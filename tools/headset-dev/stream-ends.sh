#!/bin/sh
# stream-ends.sh N (as root on the headset, vrstream.sh in /root, the PC's SteamVR free): N streams started and ended; after each: the pids of the stack, crashes and freed-too-early images of this cycle
v=$(pgrep -x vrcompositor); s=$(pgrep -x vrserver); m=$(pgrep -x monado-service); w=$(pgrep -x steam | head -1); bad=0
c0=$(dmesg | grep -c q1-core)
for n in $(seq $1); do
	t=$(date +%s); timeout 90 sh /root/vrstream.sh start >/dev/null || echo "cycle $n: no start"; a=$(( $(date +%s) - t )); sleep 14
	J=$(journalctl --since "-14s" --no-pager -o cat); f=$(echo "$J" | grep -o 'frames received [0-9.]*' | awk '{print $3}' | sort -n | head -1)
	timeout 25 sh /root/vrstream.sh stop; sleep 7
	J=$(journalctl --since "@$t" --no-pager -o cat)
	c1=$(dmesg | grep -c q1-core)
	echo "$n $(date +%T) start ${a}s fps min $f | fd fails $(echo "$J" | grep -c 'Failed to create a new FD') tracking stops $(echo "$J" | grep -c 'tracking stopped') cores $((c1-c0)) $([ "$(pgrep -x vrcompositor)" = "$v" ] || echo VRCOMPOSITOR) $([ "$(pgrep -x vrserver)" = "$s" ] || echo VRSERVER) $([ "$(pgrep -x monado-service)" = "$m" ] || echo MONADO) $([ "$(pgrep -x steam | head -1)" = "$w" ] || echo STEAM) avail $(awk '/MemAv/{print int($2/1024)}' /proc/meminfo) MB"
	v=$(pgrep -x vrcompositor); c0=$c1
done
