#!/bin/sh
# Native Wi-Fi on Holo: NetworkManager (what the Steam UI drives) runs wlan0 only, usb0 stays with
# systemd-networkd. wlan0 itself comes from android-modem-wifi.service (holo-android-modem.sh).
# Usage (on the headset): holo-wifi.sh install
set -e
P="networkmanager wpa_supplicant iw iproute2"
pacman -Q $P >/dev/null 2>&1 || pacman -S --needed --noconfirm $P
mkdir -p /etc/NetworkManager/conf.d
# #137 (2026-12-21, from the issue text; headset check pending): the first-boot setup's network step listed "Wired
# connection 1", NetworkManager's automatic profile for an ethernet device, and let it pass as a connection. That is
# usb0, the USB link to the PC: no gateway, no Internet. At the end of the setup Steam reboots the headset on purpose
# ("SetOOBEComplete", logind Reboot), and without a network it then stays at a blank screen, which looks like a crash.
# The profile only exists when NetworkManager manages usb0, so three layers keep it off usb0, whatever else sets
# NetworkManager's options: this file sorts last (99-, a later file of the base image's wins over an earlier one), the
# interface is also marked unmanaged by name, and NetworkManager no longer makes a default profile for any device.
rm -f /etc/NetworkManager/conf.d/10-holo-quest.conf
cat > /etc/NetworkManager/conf.d/99-holo-quest.conf <<EOF2
# NetworkManager runs the Wi-Fi only; usb0 (the USB link to the PC) stays with systemd-networkd.
[main]
dns=default
# never an automatic "Wired connection N" profile (the setup's network list showed one for usb0, #137)
no-auto-default=*
[keyfile]
unmanaged-devices=*,except:interface-name:wlan0
[device-q1-usb0]
match-device=interface-name:usb0
managed=0
[device]
wifi.backend=wpa_supplicant
wifi.scan-rand-mac-address=no
EOF2
# A "Wired connection N" profile made before (NetworkManager keeps it on disk, and q1-update keeps that folder) would
# still be listed once NetworkManager manages the interface again: remove the ethernet profiles. Wi-Fi ones stay.
for f in /etc/NetworkManager/system-connections/*; do
	[ -f "$f" ] || continue
	if grep -qE '^type=ethernet$' "$f" 2>/dev/null; then rm -f "$f"; fi
done
cat > /etc/systemd/network/10-usb0.network <<EOF2
[Match]
Name=usb0
[Network]
# USB link to the PC only (PC = 192.168.77.2). Internet comes from the Wi-Fi (NetworkManager).
Address=192.168.77.1/24
ConfigureWithoutCarrier=yes
IPv6AcceptRA=no
IPv6SendRA=no
EOF2
networkctl reload
# android-modem-wifi.service is enabled by holo-android-modem.sh install, which runs after this script
systemctl enable NetworkManager.service
# 2026-12-11: after a reboot NetworkManager listed wlan0 as "unmanaged" and the Wi-Fi stayed down until NetworkManager was
# restarted: wlan0 was created by android-modem.service 12 s after NetworkManager had started (it was there first, with
# no device to manage). NetworkManager now starts once the modem and its Wi-Fi firmware are up.
# 2026-12-18: modem startup runs in stages; the firmware (wlan0) is android-modem-wifi.service, which needs the
# core unit (QRTR, pd-mapper, remote FS, binder). Start NetworkManager after the Wi-Fi stage, not the core one.
mkdir -p /etc/systemd/system/NetworkManager.service.d
cat > /etc/systemd/system/NetworkManager.service.d/quest1-after-modem.conf <<'EOF3'
[Unit]
After=android-modem-wifi.service
Wants=android-modem-wifi.service
EOF3
# No boot stall waiting for a network (issue #114). NetworkManager's wait: 30 s when no Wi-Fi network is around.
# systemd-networkd's, which Holo's preset enables (90-systemd.preset): it waits for usb0, networkd's only link, which
# has no carrier without the USB cable, and so runs to its 120 s timeout on every wireless boot of a fresh image. The
# development headset had it masked by hand since 2026-10-05, which is why it never stalled there (2026-12-18).
systemctl disable NetworkManager-wait-online.service
systemctl mask systemd-networkd-wait-online.service

# Wi-Fi power saving only while little goes through (user, 2026-11-12): the chip sleeps between beacons when idle
# (battery), and stays awake while a stream or a download runs, where its wake-ups would delay packets. q1-wifipower
# looks at wlan0's byte counters every 2 s: power saving off above 1 MB/s, back on after 30 s below 128 kB/s. It sets
# the state again every 30 s, since a reconnection gives the driver's default (on) back.
mkdir -p /usr/local/sbin
cat > /usr/local/sbin/q1-wifipower <<'EOF2'
#!/bin/sh
D=wlan0 S=/sys/class/net/wlan0/statistics
want=on cur= calm=0 tick=0 last=
bytes() { echo $(( $(cat $S/rx_bytes 2>/dev/null || echo 0) + $(cat $S/tx_bytes 2>/dev/null || echo 0) )); }
while :; do
	now=$(bytes)
	if [ -n "$last" ] && [ "$now" -ge "$last" ]; then
		rate=$(( (now - last) / 2 ))
		if [ $rate -gt 1048576 ]; then
			want=off calm=0
		elif [ $rate -lt 131072 ]; then
			calm=$((calm + 2))
			[ $calm -ge 30 ] && want=on
		else
			calm=0
		fi
	fi
	last=$now
	tick=$((tick + 2))
	if [ "$want" != "$cur" ] || [ $tick -ge 30 ]; then
		[ -d /sys/class/net/$D ] && iw dev $D set power_save $want 2>/dev/null &&
			{ [ "$want" != "$cur" ] && echo "q1-wifipower: power saving $want"; cur=$want; }
		tick=0
	fi
	sleep 2
done
EOF2
chmod 755 /usr/local/sbin/q1-wifipower
cat > /etc/systemd/system/q1-wifipower.service <<'EOF2'
[Unit]
Description=Wi-Fi power saving only while the link is quiet (q1-wifipower)
After=NetworkManager.service

[Service]
ExecStart=/usr/local/sbin/q1-wifipower
Restart=always
RestartSec=10
Nice=10

[Install]
WantedBy=multi-user.target
EOF2
systemctl enable q1-wifipower.service

# WPA2/WPA3 transition networks on the Quest's Wi-Fi driver (2026-12-20). NetworkManager gives wpa_supplicant a PSK network
# with key_mgmt "WPA-PSK FT-PSK WPA-PSK-SHA256 SAE FT-SAE". Tried one set at a time on an access point in WPA2/WPA3
# transition mode ([WPA2-PSK+SAE-CCMP]): "WPA-PSK", "WPA-PSK FT-PSK" and "WPA-PSK WPA-PSK-SHA256" join; any set with SAE next
# to WPA-PSK makes the driver refuse the association ("Association request to the driver failed", NM: "Wi-Fi network could
# not be found"). q1-wifikeys takes SAE and FT-SAE out of a network that also has WPA-PSK, and selects it again. FT-PSK and
# SHA256 stay, and a network without WPA-PSK (WPA3 only) is not touched. It reacts to wpa_supplicant's own events, from one
# long-lived wpa_cli, so it costs nothing once the network is joined. "q1-wifikeys once" trims and exits (the unit test).
cat > /usr/local/sbin/q1-wifikeys <<'EOF2'
#!/bin/sh
W="wpa_cli -p /run/wpa_supplicant -i wlan0"
trim() {
	for id in $($W list_networks 2>/dev/null | sed -n 's/^\([0-9][0-9]*\)	.*/\1/p'); do
		k=$($W get_network $id key_mgmt 2>/dev/null)
		case " $k " in *" WPA-PSK "*) ;; *) continue;; esac
		case " $k " in *" SAE "*|*" FT-SAE "*) ;; *) continue;; esac
		n=
		for w in $k; do
			case $w in SAE|FT-SAE) ;; *) n="$n $w";; esac
		done
		$W set_network $id key_mgmt "${n# }" >/dev/null
		$W select_network $id >/dev/null
		echo "q1-wifikeys: network $id key_mgmt now${n}"
	done
}
trim
[ "$1" = once ] && exit 0
sleep 2147483647 | $W 2>/dev/null | while read -r line; do
	case "$line" in
		*"Association request to the driver failed"*|*SSID-TEMP-DISABLED*|*NETWORK-ADDED*) trim;;
	esac
done
EOF2
chmod 755 /usr/local/sbin/q1-wifikeys
cat > /etc/systemd/system/q1-wifikeys.service <<'EOF2'
[Unit]
Description=Take SAE out of Wi-Fi PSK networks for the Quest's driver (q1-wifikeys)
After=NetworkManager.service

[Service]
ExecStart=/usr/local/sbin/q1-wifikeys
Restart=always
RestartSec=5
Nice=10

[Install]
WantedBy=multi-user.target
EOF2
systemctl enable q1-wifikeys.service
