#!/bin/bash
# fluct.sh CTL SECONDS [LIVE [SEED [MODE]]]: drives lagvr's control file (CTL, lagvr.ctl in lagvr's folder) for the
# stream stall test (docs/streaming.md, "The PC's link pauses"), on the PC beside lagvr, lagvr's own random hitches
# off. MODE "drops": 4-5 fps for 1-2 s, then 72 fps for 4-7 s, again and again (the drop that started the stalls on the
# table). Otherwise abrupt swings, after the user's VRChat session of 2026-12-13 13:50 (fps per 250 ms: 72 72 52 20 8
# 20 72 72 12 4 4 4 56 68 ...): smooth 72 fps, then sudden drops to 4-25 fps or stops of 0.25-0.75 s, or fast 72 <-> 12
# swings, and back. LIVE: lagvr's "live" (0.8: frames of 150-700 KB, as a heavy world's). The same SEED gives the same
# steps (A/B runs). Logs each step with the time of day. Test tool.
CTL=$1; END=$(( $(date +%s) + ${2:-300} )); LIVE=${3:-0}; RANDOM=${4:-1}
rv() { R=$(( $1 + RANDOM % ($2 - $1 + 1) )); }
nap() { sleep "$(awk "BEGIN{printf \"%.3f\", $1/1000}")"; }
set_() { echo "$1" > "$CTL"; echo "$(date +%T.%N | cut -c1-12) $1"; }
set_ "hitches 0 base 6 live $LIVE"
if [ "$5" = drops ]; then
	while [ $(date +%s) -lt $END ]; do rv 4000 7000; nap $R; rv 180 250; set_ "base $R"; rv 1000 2000; nap $R; set_ "base 6"; done
	set_ "base 6"; exit 0
fi
while [ $(date +%s) -lt $END ]; do
	rv 2000 8000; nap $R
	rv 0 2
	case $R in
	0) rv 40 250; set_ "base $R"; rv 250 1500; nap $R; set_ "base 6" ;;
	1) rv 250 750; set_ "hitch $R" ;;
	2) rv 3 8; n=$R
	   while [ $n -gt 0 ]; do set_ "base 80"; rv 250 500; nap $R; set_ "base 6"; rv 250 500; nap $R; n=$((n - 1)); done ;;
	esac
done
set_ "base 6"
