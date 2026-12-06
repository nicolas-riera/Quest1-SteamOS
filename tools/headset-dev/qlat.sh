#!/bin/sh
# qlat.sh [SECONDS]: how long the Wi-Fi firmware takes to answer a station query (`iw station dump`), every 0.5 s:
# "time ms". 5-50 ms normally; 0.5-2.5 s was seen in one worn session's stalls (2026-12-06), not when they were
# reproduced. Run it in the background with its output on /userdata. Test tool.
end=$(( $(date +%s) + ${1:-1800} ))
while [ $(date +%s) -lt $end ]; do
	a=$(date +%s%N); iw dev wlan0 station dump >/dev/null 2>&1; b=$(date +%s%N)
	echo "$(date +%T.%N | cut -c1-12) $(( (b - a) / 1000000 ))"
	sleep 0.5
done
