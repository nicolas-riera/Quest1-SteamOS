#!/bin/sh
# On external power, a hardware poweroff starts XBL again just to boot q1charger.
# Stage an exitrd only for systemd-poweroff.service, after normal service teardown.
if [ "${1:-}" = stage ]; then
	set -eu
	charger=/usr/local/sbin/q1charger
	busybox=/run/holo-init/busybox
	[ -x "$charger" ] && [ -x "$busybox" ] || exit 0
	[ ! -e /run/initramfs ] || exit 0
	"$charger" --check || exit 0
	# systemd only looks for /run/initramfs/shutdown. Publish the entire tree at once.
	dir=$(mktemp -d /run/q1-charge.XXXXXX)
	mkdir -p "$dir/bin" "$dir/dev" "$dir/proc" "$dir/sys" "$dir/run/credentials" "$dir/run/host" "$dir/oldroot"
	install -m755 "$busybox" "$dir/bin/busybox"
	ln -s busybox "$dir/bin/sh"
	install -m755 "$charger" "$dir/bin/q1charger"
	# the picture's font (installer/parts.py), without which q1charger draws its own digits
	[ ! -f /usr/lib/quest1/charger.ttf ] || install -m644 /usr/lib/quest1/charger.ttf "$dir/q1charger.ttf"
	install -m755 "$0" "$dir/shutdown"
	mv -T "$dir" /run/initramfs
	exit 0
fi

# systemd-shutdown has sent its final signals and switched root to RAM. PID 1
# must never exit. A missing input device or failed blank falls back to poweroff.
[ "$$" = 1 ] || exit 2
exec >/dev/kmsg 2>&1
/bin/busybox sync
if [ "$1" = poweroff ] && /bin/busybox umount -l /oldroot; then
	echo "q1charger: detached SteamOS, entering charger mode"
	# Unlike a cold charger boot, PID 1 can still be confined to CPUs 4-7 by
	# q1-cpuset. Keep those CPUs available and let both clusters idle at minimum.
	for policy in /sys/devices/system/cpu/cpufreq/policy*; do
		[ ! -w "$policy/scaling_governor" ] || echo powersave > "$policy/scaling_governor"
	done
	# The shutdown's white fade (q1-led bye) would paint over the charge's colour: held while the charger runs
	bye=
	[ ! -r /run/q1-led-bye.pid ] || read -r bye < /run/q1-led-bye.pid
	[ -z "$bye" ] || kill -STOP "$bye"
	# A hot headset's full fan (q1-fan-bye) was for the shutdown: in charger mode it follows the temperature again
	for full in /sys/class/hwmon/hwmon*/full; do
		[ ! -w "$full" ] || echo 0 > "$full"
	done
	/bin/q1charger --handoff
	[ -z "$bye" ] || kill -CONT "$bye" # it gave up: the fade goes on until the power off
fi
echo "q1charger: falling back to $1"
while :; do
	case "$1" in
	reboot|kexec) /bin/busybox reboot -f ;;
	halt) /bin/busybox halt -f ;;
	*) /bin/busybox poweroff -f ;;
	esac
	/bin/busybox sleep 2
done
