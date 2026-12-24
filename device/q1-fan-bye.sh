#!/bin/sh
# q1-fan-bye (quest1-fan-bye.service, at a power off only): a hot headset keeps its fan at full speed until the power
# goes. A cool one is left as it is. The kernel's fan driver owns the speed: its `full` attribute
# (kernel/fan-full.patch) holds it with the panels off, one write is enough (docs/performance.md, 2026-12-24).
# Always exits 0: a power off is never failed.
SOC_HOT=650       # the tsens zones, 0.1 C: idle 54-56 C, streaming 74-85 C (2026-11-11)
BATTERY_HOT=38000 # the battery zone, 0.001 C

soc=0
battery=0
for zone in /sys/class/thermal/thermal_zone*; do
	# some zones answer "Invalid argument": skipped
	read -r type 2>/dev/null < "$zone/type" || continue
	read -r temp 2>/dev/null < "$zone/temp" || continue
	case "$temp" in '' | *[!0-9]*) continue ;; esac
	case "$type" in
	tsens_tz_sensor*) [ "$temp" -le "$soc" ] || [ "$temp" -ge 1500 ] || soc=$temp ;;
	battery) battery=$temp ;;
	esac
done

[ "$soc" -ge "$SOC_HOT" ] || [ "$battery" -ge "$BATTERY_HOT" ] || exit 0
heat="SoC $((soc / 10)) C, battery $((battery / 1000)) C"
for full in /sys/class/hwmon/hwmon*/full; do
	if [ -w "$full" ] && echo 1 2>/dev/null > "$full"; then
		echo "q1-fan-bye: $heat: fan at full speed until the power goes"
		exit 0
	fi
done
echo "q1-fan-bye: $heat, but this kernel cannot hold the fan (older boot image)"
exit 0
