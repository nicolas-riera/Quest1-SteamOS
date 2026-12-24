#!/bin/sh
# Battery state for Steam (every 5 s): q1-battery. The power LED: q1-led (src/q1led), its effects chosen in
# /etc/quest1/led.conf (`q1-led set effect=... color=...`, `q1-led list`); by default the battery's colours below.
#
# Steam: on the Steam Frame (-steamframe), Steam reads the battery from /run/vpower/ (steamclient's
# battery manager, query mode 3) before the Deck's /sys/class/power_supply/BAT* and SDL: without it
# it fell back to SDL, which has no charge time ("?h ?min"). Files: battery_percent,
# secs_until_battery_full, secs_until_shutdown_request, ac_status (Connected / Disconnected),
# battery_status (Charging / Discharging / Full). The times are UPower's (averaged rate).
# secs_until_shutdown_request is when Steam powers the headset off: 0 makes it shut down at once
# (it did, 2026-11-03), so it is never under 60 s except on an empty battery without charger; when
# UPower has no time to empty (charging) it is estimated from the charge and the current.
#
# LED (the PMI8998 RGB LED, /sys/class/leds/{red,green,blue}), q1-led's default effect, as on the stock Quest 1
# (q1-battery drew it until 2026-12-04):
#  - under 10 % (config_lowBatteryWarningLevel): red, steady (Meta's
#    config_notificationsBatteryLowAnimation is empty);
#  - charging: orange, green when full or from 98 % (config_oculusFullBatteryLevel), asleep too;
#  - on battery: white while the headset is on (user, 2026-11-03), off in standby
#    (/run/quest1-standby).
# Meta's BatteryService sets the battery colours through the Monterey light HAL (framework-res:
# low 0xff0000, medium 0xff4600, full 0x00ff00), each channel scaled by the HAL's 0.2745 (70/255):
# red 70, orange 70/19, green 70; white the same 70. The bootloader leaves it lit (yellow) and
# nothing turned it off before.
#
# Run as root: sh holo-battery.sh install
set -e
[ "$1" = install ] || { echo "usage: $0 install" >&2; exit 2; }

cat > /usr/local/sbin/q1-battery <<'EOF'
#!/bin/sh
# q1-battery: /run/vpower for Steam (device/holo-battery.sh); the power LED is q1-led's.
P=/sys/class/power_supply
V=/run/vpower
U="org.freedesktop.UPower /org/freedesktop/UPower/devices/battery_battery org.freedesktop.UPower.Device"
# The shell's own read instead of cat, grep and awk (2026-12-22): this loop started 4.8 programs a second for values used
# every 5 s, a third of all the headset started, and with little memory left each start waited for some to be freed.
put() { # file value: written only when it changes, atomically
	cur=
	{ read -r cur <"$V/$1"; } 2>/dev/null
	[ "$cur" = "$2" ] && return
	echo "$2" >$V/.$1 && mv $V/.$1 $V/$1
}
trap 'exit 0' TERM INT
mkdir -p $V
n=0 full=0 left=0 last= said=3600
while :; do
	# The power-supply driver may still be probing. Never publish an
	# empty reading as zero charge.
	if ! read -r level < "$P/battery/capacity" || ! read -r status < "$P/battery/status"; then
		sleep 1
		continue
	fi
	case $level in '' | *[!0-9]*) sleep 1; continue ;; esac
	usb=0 dc=0
	{ read -r usb <$P/usb/online; read -r dc <$P/dc/online; } 2>/dev/null
	ac=Disconnected
	case $usb$dc in *1*) ac=Connected ;; esac
	case $status in
	Charging | Full) st=$status ;;
	*) st=Discharging; [ $ac = Connected ] && st=Charging ;; # plugged but not charging: Steam's charge limit
	esac

	put battery_percent "$level"
	put ac_status $ac
	put battery_status $st
	# UPower's estimates every 30 s, and as the charger comes or goes. Not at the first pass: a complete set is
	# published immediately, and querying the bus name while upowerd enumerates devices would block it.
	if [ $n -gt 0 ] && { [ $((n % 6)) -eq 1 ] || [ $st != "$last" ]; }; then
		full=0 left=0
		# It runs: a link to an ID, not to a file, so -L (-e is always false: no time to full, "0h 0min", 2026-12-22).
		if [ -L /run/systemd/units/invocation:upower.service ]; then
			set -- $(busctl --timeout=1s get-property $U TimeToFull TimeToEmpty 2>/dev/null) # "x 0", "x 5400"
			full=${2:-0} left=${4:-0}
		fi
	fi
	last=$st
	empty=$left
	if [ "$empty" -le 0 ]; then # µAh left / µA drawn (at least 0.5 A when charging)
		cf=0 cn=0
		# A read that fails leaves nothing, and the division by it ended this script: Steam kept the battery's last level until a
		# restart (2026-12-24). The time stays what it was then.
		if { read -r cf <$P/battery/charge_full && read -r cn <$P/battery/current_now; } 2>/dev/null; then
			cn=${cn#-}
			[ "$cn" -lt 500000 ] && cn=500000
			empty=$((cf * level / 100 * 3600 / cn))
		else
			empty=$said
		fi
	fi
	[ "$empty" -lt 60 ] && { [ "$level" -gt 0 ] || [ $st != Discharging ]; } && empty=60
	put secs_until_battery_full "$full"
	put secs_until_shutdown_request "$empty"
	said=$empty
	n=$((n + 1))
	sleep 5 &
	wait $!
done
EOF
chmod 755 /usr/local/sbin/q1-battery

cat > /etc/systemd/system/quest1-battery.service <<'EOF'
[Unit]
Description=Quest 1 battery state for Steam (/run/vpower)
Wants=upower.service

[Service]
ExecStart=/usr/local/sbin/q1-battery
Restart=on-failure
RestartSec=5
Nice=10

[Install]
WantedBy=multi-user.target
EOF
install -Dm755 "$(dirname "$0")/q1-charge-poweroff.sh" /usr/local/sbin/q1-charge-poweroff
cat > /etc/systemd/system/quest1-charge-poweroff.service <<'EOF'
[Unit]
Description=Enter Quest charger mode directly on plugged-in shutdown
DefaultDependencies=no
After=shutdown.target umount.target final.target
Before=systemd-poweroff.service
RefuseManualStart=yes

[Service]
Type=oneshot
ExecStart=/usr/local/sbin/q1-charge-poweroff stage
TimeoutStartSec=5s
StandardOutput=kmsg
StandardError=kmsg

[Install]
WantedBy=systemd-poweroff.service
EOF
systemctl enable quest1-charge-poweroff.service
# A hot headset that powers off keeps its fan at full speed until the power goes (q1-fan-bye; not at a restart or a sleep).
# Nothing runs before: one short job among the first of the shutdown.
install -Dm755 "$(dirname "$0")/q1-fan-bye.sh" /usr/local/sbin/q1-fan-bye
cat > /etc/systemd/system/quest1-fan-bye.service <<'EOF'
[Unit]
Description=Fan: full speed while a hot headset powers off
DefaultDependencies=no

[Service]
Type=oneshot
ExecStart=/usr/local/sbin/q1-fan-bye
TimeoutStartSec=5s
StandardOutput=kmsg
StandardError=kmsg

[Install]
WantedBy=poweroff.target
EOF
systemctl enable quest1-fan-bye.service
# the power LED (src/q1led, built into /usr/local/sbin by tools/build-native.sh)
cat > /etc/systemd/system/quest1-led.service <<'EOF'
[Unit]
Description=Quest 1 power LED and its effects (q1-led, /etc/quest1/led.conf)

[Service]
ExecStart=/usr/local/sbin/q1-led daemon
Nice=5
Restart=on-failure
RestartSec=5

[Install]
WantedBy=multi-user.target
EOF
systemctl daemon-reload
# While the headset shuts down or restarts: white, fading in and out, until the power goes. It starts with the first of the stop
# jobs (no default dependencies, so not held back until the target), after the daemon's last write, is never stopped by the
# shutdown, and outlives systemd's last kill by its name ('@': q1led.c, bye_main)
cat > /etc/systemd/system/quest1-led-bye.service <<'EOF'
[Unit]
Description=Power LED: shutting down
DefaultDependencies=no
Conflicts=quest1-led.service
After=quest1-led.service

[Service]
ExecStart=@/usr/local/sbin/q1-led @q1-led bye
SendSIGKILL=no

[Install]
WantedBy=poweroff.target reboot.target halt.target
EOF
systemctl enable quest1-battery.service quest1-led.service quest1-led-bye.service
systemctl restart quest1-battery.service
