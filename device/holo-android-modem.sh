#!/bin/sh
# Bring up the modem subsystem natively, which hosts the WCN3990 Wi-Fi firmware on MSM8998, and
# then the qcacld host driver (wlan0). Same daemons Android's init.monterey.rc starts, run from
# the read-only system_a mount: the modem writes its usual EFS data (modemst1/2), as under Android, and its RFS files
# (/persist/rfs) in memory.
# Usage: holo-android-modem prep | rpc | core | wifi | start | stop
#
# 2026-12-18: split in stages so the boot critical chain does not wait for the Wi-Fi firmware.
#   prep  Meta's partitions locked, by-name links, /persist and the RFS dirs: android-tracking-setup.service and the rest.
#   rpc   QRTR, pd-mapper and remote storage for the ADSP.
#   core  Subsystem reference and the binder managers that the
#         tracking stack needs. Was 6.5 s at boot, of which 6 s were fixed sleeps; now each daemon is
#         polled for (wait_proc) with only short registration pauses.
#   wifi  cnss-daemon and the WCN3990 firmware (wlan0): NetworkManager starts after this unit.
# Never stop or restart the modem: stop() just reports that it stays up until reboot.
set -e
E="env ANDROID_ROOT=/system ANDROID_DATA=/data ANDROID_RUNTIME_ROOT=/apex/com.android.runtime"
L=/run/android-modem
V=/system/vendor/bin

# What makes this headset start, and what Meta measured for it alone: nothing here ever writes them (AGENTS.md, section 2), and since
# 2026-12-24 the kernel refuses it, whoever asks, until the next start. What is written: boot_a/b and the slots' marks (updates),
# modemst1/2, fsg and fsc (the modem, through rmt_storage), userdata.
LOCKED="xbl_a xbl_b abl_a abl_b tz_a tz_b rpm_a rpm_b hyp_a hyp_b pmic_a pmic_b keymaster_a keymaster_b cmnlib_a cmnlib_b
	cmnlib64_a cmnlib64_b devcfg_a devcfg_b ovrtz_a ovrtz_b modem_a modem_b bluetooth_a bluetooth_b apdp msadp cdt ddr dip dpo
	devinfo sec splash persist private vision"
locked() { for x in $LOCKED; do [ "$x" = "$1" ] && return 0; done; return 1; }

prep() {
	[ -e $L/prep ] && { echo "modem prep already done this boot"; return 0; }
	mkdir -p $L /dev/block/bootdevice/by-name /dev/socket
	# Android's by-name partition links
	for u in /sys/class/block/sd*/uevent; do
		n=$(sed -n 's/^PARTNAME=//p' "$u"); d=$(sed -n 's/^DEVNAME=//p' "$u")
		[ -n "$n" ] || continue
		ln -sf "/dev/$d" "/dev/block/bootdevice/by-name/$n"
		! locked "$n" || blockdev --setro "/dev/$d" || echo "android-modem: $n could not be locked" >&2
	done
	# /persist = the "private" partition on Oculus devices (fstab.monterey): the headset's calibration. Read only; until 2026-12-24 it
	# was mounted for writing, as Android does, for the one file of 5 bytes that the modem's tftp_server writes at each start
	# (rfs/msm/mpss/server_check.txt). That folder is a copy in memory now.
	mkdir -p /persist
	mountpoint -q /persist || mount -t ext4 -o ro,noload,nosuid,nodev /dev/block/bootdevice/by-name/private /persist
	if [ -d /persist/rfs ] && ! mountpoint -q /persist/rfs; then
		cp -a /persist/rfs $L/rfs 2>/dev/null || true # (its SELinux labels cannot be copied)
		mount --bind $L/rfs /persist/rfs
	fi
	# Android 10 path of persist; tftp_server drops root for vendor_rfs (2951) and needs these dirs
	mkdir -p /mnt/vendor/persist
	mountpoint -q /mnt/vendor/persist || mount --rbind /persist /mnt/vendor/persist
	mkdir -p /data/vendor/tombstones/rfs/modem /data/vendor/wifi/wpa/sockets /data/vendor/wifi/sockets
	chown -R 2951:2951 /data/vendor/tombstones/rfs
	chmod 0771 /data/vendor/tombstones/rfs /data/vendor/tombstones/rfs/modem
	# remote file system dirs tftp_server (uid 2903) writes through; android-tracking setup also creates them
	for d in lpass slpi cdsp tn; do
		mkdir -p /data/vendor/tombstones/rfs/$d
		chown 2903:2903 /data/vendor/tombstones/rfs/$d
		chmod 0770 /data/vendor/tombstones/rfs/$d
	done
	# a modem crash restarts only the modem instead of rebooting the whole headset
	for s in /sys/bus/msm_subsys/devices/*; do echo RELATED > "$s/restart_level"; done

	# IPC router security rules (who may talk to which modem QMI service), as Android's vendor.irsc_util
	$E $V/irsc_util /vendor/etc/sec_config > $L/irsc_util.log 2>&1 || true
	touch $L/prep
}

# Polls until the exact process comm name $1 exists (up to 3 s, 50 ms steps). Reads /proc/<pid>/comm with the
# shell's builtin read instead of spawning pgrep: at boot on 2026-12-18 the four daemons were running by 5.53 s
# but the five cold pgrep spawns (each reloading procps through the I/O-saturated disk) kept the rpc unit from
# completing until 7.05 s. Never matches a command line, so it cannot match the caller itself (AGENTS.md, 2).
wait_proc() { # NAME [TRIES of 50 ms]
	n=0
	while :; do
		for c in /proc/[0-9]*/comm; do
			[ -r "$c" ] || continue
			IFS= read -r comm < "$c" || continue
			[ "$comm" = "$1" ] && return 0
		done
		n=$((n + 1))
		[ "$n" -ge "${2:-60}" ] && return 1
		sleep 0.05
	done
}

# One that takes long to appear (a first start, cold storage) is waited for 30 s, then the rest goes on: this stage given up for one of them
# left the headset without Wi-Fi, Bluetooth and sound until a restart, on the setup's network page the first time (2026-12-24, by reading).
rpc_up() {
	wait_proc "$1" 600 || echo "android-modem: $1 is not seen after 30 s: going on" >&2
}

rpc() {
	[ ! -e "$L/started" ] && [ ! -e "$L/rpc" ] || return 0
	[ ! -e "$L/rpc-starting" ] || return 1
	touch "$L/rpc-starting"
	# pd-mapper serves the protection-domain list (from the modem partition's *.jsn) that icnss
	# looks up once per boot to follow the modem's Wi-Fi user PD and the ADSP its PDRs. qrtr-ns
	# first, then pd-mapper, so pd-mapper can register with the IPC router.
	setsid $E $V/qrtr-ns -f > $L/qrtr-ns.log 2>&1 &
	rpc_up qrtr-ns
	setsid $E $V/pd-mapper > $L/pd-mapper.log 2>&1 &
	rpc_up pd-mapper
	sleep 0.3 # let pd-mapper register its QRTR service before the ADSP asks for its PDRs
	# Both daemons start at once and are polled together: they are independent, and waiting for
	# each in turn made the rpc stage pay two polls in series (2026-12-19).
	for d in rmt_storage tftp_server; do
		setsid $E $V/$d > $L/$d.log 2>&1 &
	done
	rpc_up rmt_storage
	rpc_up tftp_server
	mv "$L/rpc-starting" "$L/rpc"
}

core() {
	# Once per boot only: reloading the modem after a shutdown from Linux hangs the SoC
	# (watchdog bite -> panic -> reboot into Android).
	[ -e $L/started ] && { echo "modem core already started this boot"; return 0; }
	touch $L/started
	# Hold a reference on the modem subsystem (pm-service does this on Android)
	setsid sh -c 'exec 3</dev/subsys_modem; echo $$ > /run/android-modem/subsys.pid; exec sleep infinity' &
	# The system and vendor binder managers (cnss-daemon and the tracking stack need them; the
	# Android HALs use hwservicemanager, started by android-hwservicemanager.service).
	setsid $E /system/bin/servicemanager > $L/servicemanager.log 2>&1 < /dev/null &
	wait_proc servicemanager || echo "android-modem: servicemanager did not start" >&2
	setsid $E $V/vndservicemanager /dev/vndbinder > $L/vndservicemanager.log 2>&1 < /dev/null &
	# comm is truncated to 15 characters, hence the name without its last two letters
	wait_proc vndservicemanag || echo "android-modem: vndservicemanager did not start" >&2
	sleep 0.2 # let both binder managers accept registrations
}

wifi() {
	[ -e $L/wifi-started ] && { echo "modem wifi already started this boot"; return 0; }
	[ -e $L/started ] || { echo "android-modem: core not started" >&2; return 1; }
	touch $L/wifi-started
	# cnss-daemon blocks in libbinder until a binder context manager exists, and only then sends
	# the board data file (bdwlan.bin) the Wi-Fi firmware waits for before FW_READY.
	# vendor binary using the system libnl: give the default linker namespace the system libs
	# The preload answers for Android's peripheral manager, absent here: cnss-daemon looked for it for 5 s before it
	# sent anything to the firmware (src/q1pmclient, 2026-12-21).
	P=/data/local/tmp/libq1pmclient.so
	[ -s $P ] && P="LD_PRELOAD=$P" || P=
	setsid $E $P LD_LIBRARY_PATH=/system/lib64/vndk-29:/system/lib64/vndk-sp-29:/system/lib64 $V/cnss-daemon -n -l > $L/cnss-daemon.log 2>&1 &
	wait_proc cnss-daemon || echo "android-modem: cnss-daemon did not start" >&2
	sleep 0.5 # let cnss-daemon register with servicemanager before the firmware load asks for its board data
	echo 1 > /sys/kernel/boot_wlan/boot_wlan 2>/dev/null || true  # EALREADY once loaded
}

start() {
	prep
	rpc
	core
	wifi
}

stop() {
	# Never shut the modem down: Linux cannot stop it cleanly ("modem shutdown request
	# rejected") and the next load hangs the SoC. Daemons and the subsystem stay up until reboot.
	echo "android-modem: left running until reboot"
}

case "$1" in
prep | rpc | core | wifi | start | stop) "$1" ;;
install)
	cat > /etc/systemd/system/android-modem-prep.service <<'EOF2'
[Unit]
Description=Android modem: by-name links, /persist and RFS dirs (early step)
Requires=holo-android-blobs.service
After=holo-android-blobs.service

[Service]
Type=oneshot
RemainAfterExit=yes
ExecStart=/usr/local/sbin/holo-android-modem prep

[Install]
WantedBy=multi-user.target
EOF2
	cat > /etc/systemd/system/android-modem-rpc.service <<'EOF2'
[Unit]
Description=Android modem subsystem: QRTR, pd-mapper and remote storage for the ADSP
Requires=android-modem-prep.service
After=android-modem-prep.service

[Service]
Type=oneshot
RemainAfterExit=yes
ExecStart=/usr/local/sbin/holo-android-modem rpc

[Install]
WantedBy=multi-user.target
EOF2
	cat > /etc/systemd/system/android-modem.service <<'EOF2'
[Unit]
Description=Android modem subsystem: subsystem reference and binder managers
Requires=android-modem-rpc.service
After=android-modem-rpc.service

[Service]
Type=oneshot
RemainAfterExit=yes
ExecStart=/usr/local/sbin/holo-android-modem core
ExecStop=/usr/local/sbin/holo-android-modem stop

[Install]
WantedBy=multi-user.target
EOF2
	cat > /etc/systemd/system/android-modem-wifi.service <<'EOF2'
[Unit]
Description=Android modem Wi-Fi: cnss-daemon and the WCN3990 firmware (wlan0)
Requires=android-modem.service
After=android-modem.service

[Service]
Type=oneshot
RemainAfterExit=yes
ExecStart=/usr/local/sbin/holo-android-modem wifi
ExecStop=/usr/local/sbin/holo-android-modem stop

[Install]
WantedBy=multi-user.target
EOF2
	systemctl daemon-reload
	systemctl enable android-modem-prep.service android-modem-rpc.service android-modem.service android-modem-wifi.service
	;;
esac
