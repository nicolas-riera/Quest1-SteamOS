#!/bin/sh
# Make Meta's Android blobs usable from native Holo (libhybris), without running Android.
# Everything is read-only or in RAM: system and modem (partitions or bundled images) are mounted ro, overrides in tmpfs.
# Installed as /usr/local/sbin/holo-android-blobs, run by holo-android-blobs.service.
set -e
part() { echo /dev/$(grep -l "PARTNAME=$1\$" /sys/class/block/sd*/uevent | head -1 | cut -d/ -f5); }
# Meta's files bundled in the SteamOS image (full install from the PC installer: no Android partitions left;
# installer/parts.py takes them from Meta's OTA: system as a directory without what native Holo never uses,
# installer/meta-exclude.txt, and the modem image), else the headset's own partitions (dual boot)
M=/usr/lib/quest1/meta
src() { if [ -f "$M/$1.img" ]; then echo "-o loop $M/$1.img"; else echo "$(part ${1}_a)"; fi; }

# /android = system_a (system-as-root); /system, /vendor, /apex like on Android
# /system too: a fresh image has none (the development image got it from device/enter.sh, so this went unseen)
mkdir -p /android /system /firmware /apex
if [ -d $M/system/system ]; then
	mountpoint -q /android || { mount --bind $M/system /android && mount -o remount,bind,ro /android; }
else
	mountpoint -q /android || mount -t ext4 -o ro,noload $(src system) /android
fi
mountpoint -q /system || mount --bind /android/system /system
# /vendor as on a Quest 1 (no vendor partition: a link into system): libhybris's library path and Android's
# linker config look there first. The development image got it from device/enter.sh, a fresh image has none.
[ -L /vendor ] || [ -e /vendor ] || ln -s /system/vendor /vendor
mountpoint -q /apex || mount -t tmpfs -o mode=755 tmpfs /apex
for a in /android/system/apex/*; do
	n=$(basename "$a"); n=${n%.release}
	mkdir -p "/apex/$n"; mountpoint -q "/apex/$n" || mount --bind "$a" "/apex/$n"
done

# /firmware = modem_a (NON-HLOS vfat: GPU zap shader, ADSP, venus, wlan...)
# Android's options (fstab.monterey): world-readable, the modem's tftp_server (uid vendor_rfs) reads wlanmdsp.mbn
mountpoint -q /firmware || mount -t vfat -o ro,shortname=lower,uid=1000,gid=1000,dmask=222,fmask=333 $(src modem) /firmware
mountpoint -q /system/vendor/firmware_mnt || mount --bind /firmware /system/vendor/firmware_mnt

# one directory for the kernel firmware loader (it takes a single path)
mkdir -p /run/fw
for f in /system/vendor/firmware/* /firmware/image/*; do ln -sf "$f" /run/fw/; done
echo -n /run/fw > /sys/module/firmware_class/parameters/path
# A file missing there: the kernel asks user space for it (FW_LOADER_USER_HELPER_FALLBACK) and nobody has it. Without
# ueventd nobody answered either, and each such request lasted the whole timeout: the modem, whose optional debug policy
# (msadp) is an empty file, started 2 s late at each boot, the Wi-Fi with it. udev answers "no" at once (2026-12-21).
rule() { # name, its one line
	[ "$(cat /etc/udev/rules.d/$1 2>/dev/null)" = "$2" ] && return
	echo "$2" > /etc/udev/rules.d/$1
	udevadm control --reload 2>/dev/null || true
}
rule 60-quest1-firmware.rules 'SUBSYSTEM=="firmware", ACTION=="add", ATTR{loading}="-1"'
# udev reads a disk's partitions again when a program that wrote to the disk closes it, and all of them go away for a moment: on the
# headset's own storage only our updates write there (installer/gpt.py), a few bits of a table whose partitions stay the same (2026-12-24)
rule 61-quest1-disk.rules 'SUBSYSTEM=="block", ENV{DEVTYPE}=="disk", DEVPATH=="*.ufshc/*", OPTIONS+="nowatch"'
echo 2 > /sys/class/firmware/timeout   # (before udev runs)

# HAL selection normally comes from ro.hardware/ro.board.platform: point the defaults at the Qualcomm HALs
H=/system/vendor/lib64/hw
mkdir -p /run/hwov/up /run/hwov/work
mountpoint -q $H || mount -t overlay overlay -o lowerdir=$H,upperdir=/run/hwov/up,workdir=/run/hwov/work $H
ln -sf vulkan.msm8998.so $H/vulkan.default.so
ln -sf gralloc.msm8998.so $H/gralloc.default.so

# ro.vendor.hw.deviceid / ro.vendor.product.model_extended: Android's board_init sets these at boot from
# libdeviceid (/sys/devices/soc0/platform_version); board_init never runs under SteamOS, so the sensors HAL fails
# to read the hardware rev ("syncboss_hal_hw_rev.c: Failed to read property ro.vendor.hw.deviceid") and then skips
# configuring the controller whitelist mode, which secure controller pairing (Touch Plus) needs. board_init with no
# argument only reads and dumps (--setprops would write, which it can't on our read-only area); seed its values so
# they are right for this board, not hardcoded. 2026-12-29.
bi=$(/vendor/bin/board_init 2>/dev/null || true)
devid=$(printf '%s\n' "$bi" | sed -n 's/^device id: *\([0-9][0-9]*\).*/\1/p')
modelx=$(printf '%s\n' "$bi" | sed -n 's/^model: *\([A-Za-z0-9_]*\).*/\1/p')

# bionic system property area (single "pre-split" file). Written to a new file and renamed:
# running bionic processes keep their mapping of the old inode (rewriting it in place could
# SIGBUS them). persist.ovr.skipctrlfwupdate=1: Meta's tracking stack must never start a
# controller firmware update (docs/tracking-6dof.md).
python3 /usr/local/lib/holo/mkproparea.py /dev/__properties__.new \
	-s ro.hardware=monterey -s ro.boot.hardware=monterey -s ro.board.platform=msm8998 \
	-s hwservicemanager.ready=true -s service.sf.present_timestamp=0 \
	-s ro.boot.slot_suffix=_a \
	-s persist.ovr.skipctrlfwupdate=1 \
	${devid:+-s ro.vendor.hw.deviceid=$devid} ${modelx:+-s ro.vendor.product.model_extended=$modelx} \
	/android/system/build.prop /android/system/vendor/build.prop /android/system/etc/prop.default /android/default.prop
chmod 0644 /dev/__properties__.new
mv -f /dev/__properties__.new /dev/__properties__
