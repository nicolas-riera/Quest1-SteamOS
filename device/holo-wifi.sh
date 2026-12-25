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
# looks at wlan0's byte counters every 2 s: power saving off above 128 kB/s, back on after 30 s below that. A new
# association gives the driver's default (on) back, while the kernel still says off and does nothing when told so again
# (nl80211_set_power_save: "if (state == wdev->ps) return 0"): then it goes on and off, once (2026-12-25).
# 2026-12-25: never on while a stream's program runs, however quiet its link: SteamVR on the PC complained of a ping of 100
# to 200 ms. A sleeping chip gets a packet at the next beacon only: from the PC to the headset 95 ms (median) with power
# saving, 1 ms without. The program is looked for every 30 s of quiet and no more: one pgrep is 60 ms of CPU. It took 1 MB/s to
# wake the chip until then, so a connection's first seconds, small packets, went to a chip that slept.
mkdir -p /usr/local/sbin
cat > /usr/local/sbin/q1-wifipower <<'EOF2'
#!/bin/sh
D=wlan0 S=/sys/class/net/wlan0/statistics
want=on cur= calm=0 tick=0 last= links= again=0
while :; do
	n=$links; { read -r n <$S/../carrier_changes; } 2>/dev/null
	[ "$n" = "$links" ] || { links=$n again=2; } # done two turns later: the driver's timer starts once the keys are set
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
	if [ $again -gt 0 ]; then
		again=$((again - 1))
		[ $again = 0 ] && [ $want = off ] && iw dev $D set power_save on 2>/dev/null && tick=30
	fi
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

# Protected management frames (PMF), 2026-12-25: required or not at all, never "optional". NetworkManager's
# default is "optional": wpa_supplicant and the access point then agree on them, and this driver works without, since it knows
# "required" and nothing else (MFPEnabled = (req->mfp == NL80211_MFP_REQUIRED)). Measured on an access point set to WPA2/WPA3: the
# headset's packets wait 3 x 101 ms every 1.31 s, up to 300 ms in a stream, and after some associations one packet in ten is lost.
# Without PMF, or with PMF required: none of it (docs/streaming.md, "Wi-Fi alone").
# Three things decide, before the association is asked for, at each of them (boot, wake, roam, radio off and on):
# - wifi-sec.pmf=1 below, NetworkManager's default for the profiles that say nothing: "disable";
# - sae_check_mfp in wpa_supplicant: no SAE without PMF. NetworkManager puts SAE beside WPA-PSK in every "wpa-psk" profile. It is
#   lost with wpa_supplicant's interface, so q1-wifikeys sets it each time there is one;
# - the profile itself. One saved as "sae" (Steam's, as soon as the access point has WPA3) stays WPA3, for which NetworkManager
#   requires PMF: never turned into WPA2, which any access point of the same name could then ask for. A "wpa-psk" one is joined as
#   "sae" while its access points have WPA3 only, and gets PMF from a WPA2 access point that requires them. Both in NetworkManager's
#   memory (--temporary): what is saved is not written, and counts again at the next start or when the network has WPA2 again.
cat > /etc/NetworkManager/conf.d/20-quest1-pmf.conf <<'EOF2'
[connection]
wifi-sec.pmf=1
EOF2
# It reacts to wpa_supplicant's own events, from one long-lived wpa_cli, so it costs nothing once the network is joined.
# "q1-wifikeys once" looks at the network of now and exits (the unit test).
cat > /usr/local/sbin/q1-wifikeys <<'EOF2'
#!/bin/sh
W="wpa_cli -p /run/wpa_supplicant -i wlan0"
rule() { $W set sae_check_mfp 1 >/dev/null 2>&1; }
# what the access points in sight of network $1 take: psk (WPA2 or WPA), sae, psksae or nothing. PSK-SHA256 and FT/PSK alone are neither
offers() {
	$W scan_results 2>/dev/null | S="$1" awk -F'\t' '$5 == ENVIRON["S"] {
		if ($4 ~ /[-+]PSK([+]|-(CCMP|TKIP|GCMP))/) p = "psk"
		if ($4 ~ /SAE/) s = "sae" } END { print p s }'
}
# is there an access point of network $1 that requires PMF: bit 6 of the capabilities at the end of its RSN element (48)
requires() {
	for b in $($W scan_results 2>/dev/null | S="$1" awk -F'\t' '$5 == ENVIRON["S"] { print $1 }'); do
		$W bss "$b" 2>/dev/null | awk '
			function n(p) { return index("0123456789abcdef", substr(h, p, 1)) * 16 + index("0123456789abcdef", substr(h, p + 1, 1)) - 17 }
			/^ie=/ { h = tolower(substr($0, 4)); for (p = 1; p < length(h); p += 4 + 2 * n(p + 2)) if (n(p) == 48) {
				q = p + 4 + 12; q += 4 + 8 * n(q); q += 4 + 8 * n(q) # version and group cipher, the ciphers, the key managements
				if (q < p + 4 + 2 * n(p + 2) && int(n(q) / 64) % 2) print "yes" } }'
	done | grep -q yes
}
OURS=/run/q1-wifikeys.sae # the "wpa-psk" profile that is "sae" for now, by us
# $1: the event it is for. Nothing is done twice: the profile then says what the access points call for
choose() {
	c=$(nmcli -g GENERAL.CON-UUID device show wlan0 2>/dev/null)
	[ -n "$c" ] || return
	k=$(nmcli -g 802-11-wireless-security.key-mgmt connection show "$c" 2>/dev/null)
	case $k in sae|wpa-psk) ;; *) return;; esac
	ssid=$($W list_networks 2>/dev/null | awk -F'\t' '$1 ~ /^[0-9]+$/ { print $2; exit }')
	case $k:$(offers "$ssid") in
		sae:psk*) [ "$(cat $OURS 2>/dev/null)" = "$c" ] || return; n=wpa-psk;; # its own way of joining is offered again
		wpa-psk:sae) n=sae;;
		wpa-psk:*)
			# nothing fits though it is in sight
			case "$1" in *NOT-FOUND*) requires "$ssid" || return;; *) return;; esac
			[ "$(nmcli -g 802-11-wireless-security.pmf connection show "$c" 2>/dev/null | tr -cd 0-9)" = 3 ] && return
			nmcli connection modify --temporary "$c" 802-11-wireless-security.pmf 3 || return
			echo "q1-wifikeys: the network requires protected management frames, it gets them"
			nmcli --wait 0 connection up "$c" >/dev/null
			return;;
		*) return;;
	esac
	nmcli connection modify --temporary "$c" 802-11-wireless-security.key-mgmt $n || return
	[ $n = sae ] && echo "$c" > $OURS || rm -f $OURS
	echo "q1-wifikeys: a network saved for WPA2 is joined as $n"
	nmcli --wait 0 connection up "$c" >/dev/null
}
rule
choose
[ "$1" = once ] && exit 0
sleep 2147483647 | stdbuf -oL $W 2>/dev/null | while read -r line; do
	case "$line" in
		*established*) rule;; # wpa_supplicant's interface is there, or there again
		*CTRL-EVENT-CONNECTED*|*CTRL-EVENT-NETWORK-NOT-FOUND*) choose "$line";;
	esac
done
EOF2
chmod 755 /usr/local/sbin/q1-wifikeys
cat > /etc/systemd/system/q1-wifikeys.service <<'EOF2'
[Unit]
Description=Protected management frames required or not at all, WPA3 where there is nothing else (q1-wifikeys)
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

# A line a minute on the link while a stream runs, in the journal (`quest1-log off` silences it like the others): 2026-12-25 a stream
# was unusable for some minutes and good later on the same association, and nothing told what the link had been. Once in that
# state the chip sent once a beacon only, at 40 MHz instead of 80 and with a retry for every second packet, PMF or not; why is not known
# (docs/streaming.md, "Wi-Fi alone"). 20 questions to the router in a second; no name nor address in the line.
cat > /usr/local/sbin/q1-wifiwatch <<'EOF2'
#!/usr/bin/env python3
import os, re, select, socket, struct, subprocess, time

STATE = "/run/q1-wifiwatch"

def out(*cmd):
    return subprocess.run(cmd, capture_output=True, text=True, errors="replace").stdout

def link(station, status):
    """(words on the link, packets sent, retries) from `iw station dump` and `wpa_cli status`."""
    def val(text, key, sep, default="?"):
        m = re.search(r"^\s*" + re.escape(key) + r"\s*" + sep + r"\s*(.*?)\s*$", text, re.M)
        return m[1] if m else default
    rate = val(station, "tx bitrate", ":")
    width = re.search(r"(\d+)MHz", rate)
    words = "%s, pmf %s, %s Mbit/s, %s MHz, %s dBm" % (val(status, "key_mgmt", "="), val(status, "pmf", "=", "0"), rate.split(" ")[0],
                                                     width[1] if width else "20", val(station, "signal", ":").split(" ")[0])
    return words, *(int(val(station, k, ":", "0")) for k in ("tx packets", "tx retries"))

def line(words, sent, retries, waits, asked):
    w = sorted(waits)
    held = sum(x > 50 for x in w)
    return "q1-wifiwatch: %s%s; %d packets sent, %d retries; the router's answers: %d of %d, median %.0f ms, worst %.0f, %d over 50 ms" % (
        "HELD, " if held * 4 >= asked or len(w) * 2 < asked else "", words, sent, retries, len(w), asked,
        w[len(w) // 2] if w else -1, w[-1] if w else -1, held)

def router():
    for r in open("/proc/net/route").read().splitlines()[1:]:
        f = r.split()
        if f[0] == "wlan0" and f[1] == "00000000":
            return socket.inet_ntoa(struct.pack("<I", int(f[2], 16)))

def ask(host, n=20, every=0.05):
    s = socket.socket(socket.AF_INET, socket.SOCK_RAW, socket.IPPROTO_ICMP)
    me, t0, sent, waits = os.getpid() & 0xffff, time.monotonic(), {}, []
    while time.monotonic() - t0 < n * every + 1 and len(waits) < n:
        if len(sent) < n and time.monotonic() - t0 >= len(sent) * every:
            h = struct.pack("!BBHHH", 8, 0, 0, me, len(sent))
            c = sum(struct.unpack("!4H", h))
            c = ~((c & 0xffff) + (c >> 16)) & 0xffff
            sent[len(sent)] = time.monotonic()
            s.sendto(h[:2] + struct.pack("!H", c) + h[4:], (host, 0))
        if select.select([s], [], [], 0.01)[0]:
            b = s.recv(256)[20:]
            if b[0] == 0 and struct.unpack("!H", b[4:6])[0] == me:
                waits.append((time.monotonic() - sent[struct.unpack("!H", b[6:8])[0]]) * 1000)
    return waits

def main():
    host = router()
    if not host:
        return
    words, sent, retries = link(out("iw", "dev", "wlan0", "station", "dump"), out("wpa_cli", "-p", "/run/wpa_supplicant", "-i", "wlan0", "status"))
    try:
        a, b = map(int, open(STATE).read().split())
    except (OSError, ValueError):
        a = b = 0
    with open(STATE, "w") as f:
        f.write("%d %d" % (sent, retries))
    if sent < a or retries < b:  # a new association counts from 0
        a = b = 0
    print(line(words, sent - a, retries - b, ask(host), 20))

if __name__ == "__main__":
    main()
EOF2
chmod 755 /usr/local/sbin/q1-wifiwatch
cat > /etc/systemd/system/q1-wifiwatch.service <<'EOF2'
[Unit]
Description=A line a minute on the Wi-Fi while a stream runs (q1-wifiwatch)
After=NetworkManager.service

[Service]
ExecStart=/bin/sh -c 'while sleep 60; do pgrep "vrlinkr|streami" >/dev/null && /usr/local/sbin/q1-wifiwatch; done'
Restart=always
RestartSec=10
Nice=10

[Install]
WantedBy=multi-user.target
EOF2
systemctl enable q1-wifiwatch.service
