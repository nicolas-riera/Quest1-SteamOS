#!/bin/sh
# menu-spam.sh SECONDS: a game's menu opened and closed again and again while turning, for the stream stall test
# (docs/streaming.md, "Stalls with a lagging game"): the right controller simulated connected, its stick held left,
# B pressed ~8 times a second and released 60 ms between presses, through the driver's /tmp/quest1-ctrl-press. Run one
# only: two overlap their presses, the game sees B held and its menu sticks open. Writes as steamos (/tmp has
# protected_regular). Test tool.
[ "$(id -u)" = 0 ] && exec runuser -u steamos -- sh "$0" "$@"
end=$(( $(date +%s) + ${1:-600} ))
F=/tmp/quest1-ctrl-press
trap 'printf "right stick-x 0 0\nright b 0 0\nright connected 0\n" > $F; exit 0' INT TERM
printf "right connected %s\nright stick-x -1 %s\n" ${1:-600} ${1:-600} > $F
while [ $(date +%s) -lt $end ]; do
	sleep 0.1
	echo "right b 1 0.04" > $F
done
printf "right stick-x 0 0\nright b 0 0\nright connected 0\n" > $F
