#!/bin/sh
# Bluetooth: the WCN3990's Bluetooth side on its UART (/dev/ttyHS0), driven by the kernel's hci_uart QCA
# protocol (kernel/bt-wcn3990.patch) and BlueZ, like the Steam Frame (BlueZ, no Android stack).
#
# quest1-bluetooth.service (quest1-bt):
#  - powers the chip through the bt_power rfkill (Meta's bluetooth-power driver: regulators only; the
#    kernel then turns the Bluetooth core off and on with the WCN3990's power pulses, since the supplies
#    are shared with Wi-Fi and the core keeps its state, speed included, across power cycles and reboots);
#  - gives the kernel the headset's own address: Meta keeps it in persist bluetooth/.bt_nv.bin (9 bytes:
#    01 01 06, then the 6 address bytes in NVM order), read only, and written into the NVM's BD_ADDR tag by
#    btqca (parameter nvm_bdaddr) before the NVM is downloaded. The stock NVM's address is all zeros;
#  - runs btattach (QCA protocol), which keeps the tty open: hci0 exists while the unit runs. The firmware
#    (qca/crbtfw21.tlv, qca/crnv21.bin = WCN3990 2.1) comes from Meta's vendor/firmware through /run/fw
#    (holo-android-blobs), downloaded by the kernel when btattach registers hci0 (~11 s), then bluetoothd
#    powers it on.
#
# Run as root: sh holo-bluetooth.sh install
set -e
[ "$1" = install ] || { echo "usage: $0 install" >&2; exit 2; }

cat > /usr/local/sbin/quest1-bt <<'EOF'
#!/bin/sh
# quest1-bt start|stop: the WCN3990's Bluetooth (device/holo-bluetooth.sh)
R=
for d in /sys/class/rfkill/rfkill*; do [ "$(cat $d/name 2>/dev/null)" = bt_power ] && R=$d; done
[ -n "$R" ] || { echo "quest1-bt: no bt_power rfkill" >&2; exit 1; }
U=/sys/class/tty/ttyHS0/device
case "$1" in
start)
	# the kernel asks for qca/<name>: /run/fw has Meta's firmware files flat
	[ -e /run/fw/qca ] || ln -s . /run/fw/qca
	N=/mnt/vendor/persist/bluetooth/.bt_nv.bin
	if [ -r $N ] && [ "$(od -An -tx1 -N3 $N | tr -d ' \n')" = 010106 ]; then
		od -An -tx1 -j3 -N6 $N | tr -d ' \n' > /sys/module/btqca/parameters/nvm_bdaddr
	else
		echo "quest1-bt: no address in $N, the controller keeps the NVM's" >&2
	fi
	# the UART's clock stays on: msm_serial_hs suspends 100 ms after the last transfer, and bytes the chip
	# sends meanwhile are lost (no Inquiry Complete, Disconnection Complete or incoming connection: discovery
	# hung and pads could not pair). Qualcomm's HAL wakes it with in-band sleep, which this WCN3990 doesn't
	# do here (docs/bluetooth.md).
	echo on > $U/power/control
	# a fresh chip: firmware and NVM are downloaded at hci0's first power-on
	echo 0 > $R/state; sleep 0.2
	echo 1 > $R/state; sleep 0.2
	exec btattach -B /dev/ttyHS0 -P qca -S 115200
	;;
stop)
	echo 0 > $R/state
	echo auto > $U/power/control
	;;
*) echo "usage: $0 start|stop" >&2; exit 2 ;;
esac
EOF
chmod 755 /usr/local/sbin/quest1-bt

cat > /etc/systemd/system/quest1-bluetooth.service <<'EOF'
[Unit]
Description=Quest 1 Bluetooth controller (WCN3990 on ttyHS0, hci_uart QCA)
# /run/fw (firmware) and /mnt/vendor/persist (the address) come from these
After=holo-android-blobs.service android-modem.service
Wants=android-modem.service
Before=bluetooth.service

[Service]
ExecStart=/usr/local/sbin/quest1-bt start
ExecStopPost=/usr/local/sbin/quest1-bt stop
Restart=on-failure
RestartSec=5

[Install]
WantedBy=multi-user.target
EOF

# BlueZ starts with Pairable off, so the kernel isn't "bondable": a pad paired from Steam answered "No
# Bonding", BlueZ kept no key and rejected the pad when it reconnected ("!bonded device", the pad turned off)
sed -i '/^#* *AlwaysPairable *=/d' /etc/bluetooth/main.conf
sed -i 's/^\[General\]$/[General]\nAlwaysPairable = true/' /etc/bluetooth/main.conf

# bluetoothd reads a device's service records over L2CAP channels that ask for a large receive MTU
# (libquest1_sdpmtu.so, src/btsdpmtu, built by tools/build-native.sh): with BlueZ's default 672, a Windows Mixed
# Reality controller split its 981 bytes of records in two answers and, right after pairing, never sent the
# second one; the controller then did not work until it was turned off and on (docs/bluetooth.md, "SDP and the
# WMR controllers", 2026-12-18). It also puts right BlueZ 5.84's answers to a Steam Controller's feature reports, which
# stopped it after the 255th ("A Steam Controller that stopped", 2027-01-01)
install -d /etc/systemd/system/bluetooth.service.d
cat > /etc/systemd/system/bluetooth.service.d/quest1-sdpmtu.conf <<'EOT'
[Service]
Environment=LD_PRELOAD=/usr/local/lib/libquest1_sdpmtu.so
EOT

# Game controllers for Steam (user steamos, group input). systemd's rules give joysticks and their hidraw nodes to
# the active seat session (uaccess) and leave them root 0600; Steam runs here without a logind seat session, so a
# pad paired again came up "connected" and did nothing (a DualSense, 2026-12-18). The WMR and the PS VR2 Sense controllers' hidraw
# stays root's: q1wmrd reads it, and nothing else should drive the controller.
cat > /etc/udev/rules.d/99-quest1-gamepads.rules <<'EOT'
SUBSYSTEM=="input", ENV{ID_INPUT_JOYSTICK}=="?*", GROUP="input", MODE="0660"
SUBSYSTEM=="hidraw", KERNELS=="*:054C:*|*:057E:*|*:28DE:*|*:2DC8:*|*:045E:*", GROUP="input", MODE="0660"
SUBSYSTEM=="hidraw", KERNELS=="*:045E:065B.*|*:045E:065D.*|*:045E:066A.*|*:054C:0E45.*|*:054C:0E46.*", GROUP="root", MODE="0600"
EOT

systemctl daemon-reload
systemctl enable quest1-bluetooth.service bluetooth.service
