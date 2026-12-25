#!/bin/sh
# Native Wi-Fi on Holo: NetworkManager (what the Steam UI drives) runs wlan0 only, usb0 stays with
# systemd-networkd. wlan0 itself comes from android-modem-wifi.service (holo-android-modem.sh).
# Usage (on the headset): holo-wifi.sh install
set -e
P="networkmanager wpa_supplicant iw iproute2"
pacman -Q $P >/dev/null 2>&1 || pacman -S --needed --noconfirm $P
mkdir -p /etc/NetworkManager/conf.d
cat > /etc/NetworkManager/conf.d/10-holo-quest.conf <<EOF2
# NetworkManager runs the Wi-Fi only; usb0 (the USB link to the PC) stays with systemd-networkd.
[main]
dns=default
[keyfile]
unmanaged-devices=*,except:interface-name:wlan0
[device]
wifi.backend=wpa_supplicant
wifi.scan-rand-mac-address=no
EOF2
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
# looks at wlan0's byte counters every 2 s: power saving off above 128 kB/s, back on after 30 s below that. It sets
# the state again every 30 s, since a reconnection gives the driver's default (on) back.
# 2026-12-25: never on while a stream's program runs, however quiet its link: SteamVR on the PC complained of a ping of 100
# to 200 ms. A sleeping chip gets a packet at the next beacon only: from the PC to the headset 95 ms (median) with power
# saving, 1 ms without. The program is looked for every 30 s of quiet and no more: one pgrep is 60 ms of CPU. It took 1 MB/s to
# wake the chip until then, so a connection's first seconds, small packets, went to a chip that slept.
mkdir -p /usr/local/sbin
cat > /usr/local/sbin/q1-wifipower <<'EOF2'
#!/bin/sh
D=wlan0 S=/sys/class/net/wlan0/statistics
want=on cur= calm=0 tick=0 last=
while :; do
	rx=0 tx=0 # the shell's own read: no program started but sleep (2026-12-22)
	{ read -r rx <$S/rx_bytes; read -r tx <$S/tx_bytes; } 2>/dev/null
	now=$((rx + tx))
	if [ -n "$last" ] && [ "$now" -ge "$last" ]; then
		rate=$(( (now - last) / 2 ))
		if [ $rate -gt 131072 ]; then
			want=off calm=0
		else
			calm=$((calm + 2))
			if [ $calm -ge 30 ]; then
				calm=0 want=on
				pgrep 'vrlinkr|streami' >/dev/null && want=off # (vrlinkrunthread, streaming_client: 15 letters at most)
			fi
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
# not be found"). 2026-12-25: it was cfg80211, for any SAE request (kernel/wifi-wpa3-version.patch, issue #178). Kept even so:
# with both, management frame protection is optional, which wpa_supplicant does not tell this driver, so such a network
# stays on WPA2. Steam's own profile for a network that has WPA3, transition or not, is "sae" alone, which is not touched.
# q1-wifikeys takes SAE and FT-SAE out of a network that also has WPA-PSK, and selects it again. FT-PSK and SHA256 stay,
# and a network without WPA-PSK (WPA3 only) is not touched. It reacts to wpa_supplicant's own events, from one long-lived
# wpa_cli, so it costs nothing once the network is joined. "q1-wifikeys once" trims and exits (the unit test).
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
