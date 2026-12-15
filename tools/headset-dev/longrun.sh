#!/bin/sh
# longrun.sh [HOURS] [EVERY_MIN] [WINDOW_S]: a long unattended run of the headset, for issue #16 (long sessions drift:
# vrcompositor 64-71 -> 55 fps over 90 minutes, memory and swap going). Run as root on the headset, detached:
#   systemd-run --unit=q1-longrun --property=RuntimeMaxSec=$((HOURS*3600+900)) sh /root/longrun.sh HOURS
# Every minute, to $D/res.log: memory (available, swap, zram, KGSL), load, temperature, battery, and per process of the
# stack (pid, RSS, swap, fds, threads, KGSL memory, CPU seconds). Every EVERY_MIN minutes a measuring window, to
# $D/win.log: the panels on at the lowest brightness for WINDOW_S seconds with nobody wearing the headset, through
# /run/q1-force-worn (needs Monado built with tools/headset-dev/monado-force-worn.patch), and over its last part
# vrcompositor's frame rate (the compat layer's "display:" lines), Monado's fresh frames, late commits and missed
# vsyncs (its direct_tick lines), and the GPU's busy share. The OLED panels burn in: only short windows, brightness 2
# (0 is the brightest), and the previous brightness and the flag put back on exit, whatever ends the run. When the
# flag already exists as a window starts (something else keeps the panels on, e.g. a run with a stream), the window
# leaves it as it is. vrl is vrlink's process (Steam Link VR), "-" while no stream runs.
# Ends after HOURS, or at 15 % battery. Nothing personal is logged (no window titles, no command lines).
H=${1:-8} EVERY=${2:-15} WIN=${3:-90}
D=/userdata/q1-longrun/$(date +%Y%m%d-%H%M); mkdir -p "$D"
FLAG=/run/q1-force-worn BR=/tmp/quest1-brightness LAYERLOG=/tmp/quest1-compat-vrcompositor.log
OLDBR=$(cat $BR 2>/dev/null)
brightness() { runuser -u steamos -- sh -c "echo $1 > $BR" 2>/dev/null; }
OWN=0 # 1 while a window holds the flag it created
finish() {
	[ "$OWN" = 1 ] && rm -f $FLAG
	[ -n "$OLDBR" ] && brightness "$OLDBR"
	echo "$(date '+%F %T') end ($1)" >> "$D/win.log"
	exit 0
}
trap 'finish signal' INT TERM
end=$(( $(date +%s) + H * 3600 ))
echo "$(date '+%F %T') start: $H h, a window of $WIN s every $EVERY min; previous brightness '$OLDBR'" > "$D/win.log"

pid_of() { # name [type]: the oldest process of that name (for steamwebhelper: the browser, or --type=TYPE)
	for p in $(pgrep -x "$1"); do
		if [ "$1" = steamwebhelper ]; then
			t=$(tr '\0' '\n' < /proc/$p/cmdline 2>/dev/null | grep -m1 '^--type=' | cut -d= -f2)
			[ "${t:-browser}" = "$2" ] || continue
		fi
		echo $p; return
	done
}
proc() { # label pid
	p=$2; [ -n "$p" ] && [ -d /proc/$p ] || { printf ' %s=-' "$1"; return; }
	rss=$(awk '/^VmRSS/{print int($2/1024)}' /proc/$p/status); sw=$(awk '/^VmSwap/{print int($2/1024)}' /proc/$p/status)
	th=$(awk '/^Threads/{print $2}' /proc/$p/status); fd=$(ls /proc/$p/fd 2>/dev/null | wc -l)
	k=$(cat /sys/class/kgsl/kgsl/proc/$p/kernel 2>/dev/null || echo 0)
	cpu=$(awk '{print int(($14+$15)/100)}' /proc/$p/stat)
	printf ' %s=%s/rss%s/sw%s/fd%s/th%s/kgsl%s/cpu%s' "$1" "$p" "$rss" "$sw" "$fd" "$th" $((k / 1048576)) "$cpu"
}
sample() {
	m=$(awk '/MemAvailable/{a=int($2/1024)} /SwapTotal/{t=$2} /SwapFree/{f=$2} END{print "avail " a " swap " int((t-f)/1024)}' /proc/meminfo)
	z=$(awk '{print int($3/1048576)}' /sys/block/zram0/mm_stat 2>/dev/null)
	tz=$(cat /sys/class/thermal/thermal_zone*/temp 2>/dev/null | sort -n | tail -1)
	printf '%s %s zram %s kgsl %s load %s tmax %s bat %s' "$(date '+%F %T')" "$m" "$z" \
		$(( $(cat /sys/class/kgsl/kgsl/page_alloc) / 1048576 )) "$(cut -d' ' -f1-3 /proc/loadavg | tr ' ' /)" \
		$((tz / 1000)) "$(cat /sys/class/power_supply/battery/capacity)"
	proc vrc "$(pid_of vrcompositor)"; proc vrs "$(pid_of vrserver)"; proc mon "$(pid_of monado-service)"
	proc trk "$(pid_of trackingservice)"; proc stm "$(pid_of steam)"
	proc swb "$(pid_of steamwebhelper browser)"; proc swg "$(pid_of steamwebhelper gpu-process)"
	proc vrw "$(pid_of vrwebhelper)"; proc xvf "$(pid_of Xvfb)"; proc pw "$(pid_of pipewire)"
	proc vrl "$(pid_of vrlinkrunthread)"
	echo
}
# "<seconds since boot> <GPU busy microseconds since boot>": the sum of gpu_clock_stats' levels, which reads the GPU's
# busy counters. 2026-12-15: gpubusy_accum, read before, only takes the busy time in at a GPU power transition, and
# rendering at 72 fps the GPU never sleeps: it stayed frozen for the whole window (then +50 M of 90 M us at the panels'
# end); gpu_busy_percentage reads 0 % under the performance governor Monado sets with the panels on.
gpubusy() {
	awk '{s=0; for (i=1; i<=NF; i++) s+=$i} END{printf "%s %.0f", u, s}' u="$(cut -d' ' -f1 /proc/uptime)" \
		/sys/class/kgsl/kgsl-3d0/gpu_clock_stats 2>/dev/null
}
window() {
	brightness 2
	[ -e $FLAG ] || { touch $FLAG; OWN=1; }
	t0=$(date +%s)
	settle=$((WIN / 4))
	while [ $(( $(date +%s) - t0 )) -lt "$settle" ]; do brightness 2; sleep 2; done
	ms=$(date +%s); off=$(stat -c %s $LAYERLOG 2>/dev/null || echo 0); g0=$(gpubusy)
	while [ $(( $(date +%s) - t0 )) -lt "$WIN" ]; do brightness 2; sleep 2; done
	g1=$(gpubusy)
	[ "$OWN" = 1 ] && rm -f $FLAG; OWN=0
	fps=$(tail -c +$((off + 1)) $LAYERLOG 2>/dev/null | grep -a '^display: [0-9.]* fps' | tail -n +2 |
		awk '{s+=$2; n++; if (min==""||$2<min) min=$2} END{if (n) printf "%.1f (min %.1f, %d lines)", s/n, min, n; else print "none"}')
	mon=$(journalctl -u monado --since "@$ms" --no-pager -o cat 2>/dev/null | grep 'warped (' |
		sed -E 's/.*: ([0-9.]+)\/s warped \(([0-9.]+)\/s of them fresh\).* late ([0-9]+) .*vsyncs missed ([0-9]+).*/\1 \2 \3 \4/' |
		awk 'NF==4{w+=$1; f+=$2; l+=$3; v+=$4; n++} END{if (n) printf "warped %.1f/s fresh %.1f/s late %d vsyncs missed %d (%d lines)", w/n, f/n, l, v, n; else print "none"}')
	gpu=$(echo "$g0 $g1" | awk 'NF==4 && $3>$1 {printf "%.0f %%", 100*($4-$2)/(($3-$1)*1e6)}')
	echo "$(date '+%F %T') vrcompositor $fps; monado $mon; GPU busy ${gpu:-?}" >> "$D/win.log"
}

next=0
while [ "$(date +%s)" -lt "$end" ]; do
	sample >> "$D/res.log"
	[ "$(cat /sys/class/power_supply/battery/capacity)" -le 15 ] && finish "battery at 15 %"
	if [ "$(date +%s)" -ge "$next" ]; then
		next=$(( $(date +%s) + EVERY * 60 ))
		if [ -e /run/q1-user-testing ]; then
			echo "$(date '+%F %T') window skipped: someone is wearing it" >> "$D/win.log"
		else
			window
		fi
	fi
	sleep 60
done
finish "time"
