#!/bin/sh
# wpa3-try.sh NAME PASSWORD_FILE [SECONDS] [shim]: join the WPA3 or WPA2/WPA3 network NAME for SECONDS (default 40), as Steam
# does (key-mgmt sae), then go back to the network in use now. Run as root on the headset, as a unit of its own, since the
# link it is started over goes down (docs/rootfs-build.md, "Wi-Fi: WPA3"):
#   systemd-run --unit=q1wpa3 sh /root/wpa3-try.sh "the network" /run/pw 40 shim; then: cat /run/q1wpa3.txt
# "shim": for a kernel without kernel/wifi-wpa3-version.patch. wpa_supplicant is told that nl80211 knows no attribute above
# 261, so it asks for WPA3 as older ones do, and as that patch makes of it: what comes next (driver, firmware, access
# point) is the same. Everything it makes is in /run or in memory: a restart of the headset undoes it too.
set -u
SSID=$1 PW=$(cat "$2") T=${3:-40} SHIM=${4:-}
D=/run/systemd/system/wpa_supplicant.service.d W="wpa_cli -p /run/wpa_supplicant -i wlan0"
exec > /run/q1wpa3.txt 2>&1
OLD=$(nmcli -t -g GENERAL.CONNECTION device show wlan0)
# NetworkManager takes some 10 s to have wlan0 again after wpa_supplicant's restart (2026-12-25: a fixed 5 s was too short)
ready() { for i in $(seq 25); do case "$(nmcli -t -g GENERAL.STATE device show wlan0)" in [3-9]0*|100*) return 0;; esac; sleep 1; done; return 1; }
back() {
	trap - EXIT INT TERM
	nmcli connection delete q1wpa3-try
	if [ -n "$SHIM" ]; then
		rm -f $D/q1wpa3.conf; systemctl daemon-reload; systemctl restart wpa_supplicant; sleep 2; ready
	fi
	for i in 1 2 3 4 5 6; do if [ -n "$OLD" ]; then nmcli -w 20 connection up "$OLD" ifname wlan0; else nmcli -w 20 device connect wlan0; fi >/dev/null && break; sleep 5; done
	echo "back on the network of before: $(nmcli -t -g GENERAL.STATE device show wlan0)"
}
trap back EXIT
trap 'exit 1' INT TERM
if [ -n "$SHIM" ]; then
	echo 'int genl_family_get_maxattr(void *f) { (void)f; return 261; }' > /run/q1wpa3.c
	gcc -shared -fPIC -O2 -o /run/q1wpa3.so /run/q1wpa3.c || exit 1
	mkdir -p $D; printf '[Service]\nEnvironment=LD_PRELOAD=/run/q1wpa3.so\n' > $D/q1wpa3.conf
	systemctl daemon-reload; systemctl restart wpa_supplicant; sleep 2; ready || echo 'wlan0 did not come back'
fi
nmcli connection add save no type wifi con-name q1wpa3-try autoconnect no ssid "$SSID" \
	wifi-sec.key-mgmt sae wifi-sec.psk "$PW" >/dev/null || exit 1
S=$(date '+%F %T')
nmcli -w "$T" connection up q1wpa3-try ifname wlan0 > /dev/null; echo "nmcli up: $?"
sleep 3
$W status | grep -E '^(wpa_state|key_mgmt|pmf|pairwise_cipher|group_cipher|sae_group|freq)='
nmcli -t -g GENERAL.STATE,IP4.ADDRESS device show wlan0 | sed 's/[0-9.]*\/[0-9]*/an address/'
journalctl -q --no-pager -o cat -u wpa_supplicant --since "$S" |
	grep -oE 'Association request to the driver failed|CTRL-EVENT-[A-Z-]+|(status_code|reason)=[0-9A-Z_]+|Key negotiation completed' | uniq -c
dmesg | tail -200 | grep -iE 'sae|assoc|auth' | sed -E 's/([0-9a-fA-F]{2}:){5}[0-9a-fA-F]{2}/<mac>/g' | tail -20
sleep "$T"
$W status | grep -E '^(wpa_state|key_mgmt)='; echo "internet: $(nmcli -t networking connectivity check)"
