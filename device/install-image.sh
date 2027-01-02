#!/bin/sh
# Install our whole system into a version of SteamOS, from inside its chroot (installer/parts.py, "ours"),
# once Holo, the packages (device/packages.txt) and our prebuilt binaries (tools/build-native.sh) are in place:
# the pieces no other script installs, then every device/holo-*.sh install, in dependency order. systemctl only
# enables units here (it ignores start/restart in a chroot). Idempotent.
# Usage (root, in the image's chroot): sh install-image.sh      (run from a copy of the repository's device/, with its
# tools/, src/ and installer/ beside it: the installer shows it the whole tree at /run/q1src)
# The users and groups, the holo-android-blobs and fakelogd units below were set up by hand on the development headset
# and are written here from reading it. On 2026-12-21 this script ran whole on that headset (live, not in a chroot),
# which then booted with every unit up (docs/rootfs-build.md).
set -e
D=$(cd "$(dirname "$0")" && pwd)
T=$D/../tools
U=/etc/systemd/system
say() { echo "install-image: $*"; }

# In a chroot nothing runs systemd: the scripts' daemon-reload/start/stop/is-active have nothing to talk to
# (daemon-reload fails), so they are skipped; enable/disable/mask (links only) go to the real systemctl.
if [ ! -d /run/systemd/system ]; then
	mkdir -p /run/q1-image-shim
	cat > /run/q1-image-shim/systemctl <<'EOF'
#!/bin/sh
case "$1" in
daemon-reload | daemon-reexec | start | stop | restart | reload | try-restart | reload-or-restart | is-active | kill) exit 0 ;;
esac
args=
for a; do [ "$a" = --now ] || args="$args $a"; done
exec /usr/bin/systemctl $args
EOF
	chmod 755 /run/q1-image-shim/systemctl
	export PATH=/run/q1-image-shim:$PATH
fi

# --- SSH -----------------------------------------------------------------------------------------------------
# native-setup.sh once ran before the packages were installed and could not enable sshd: a freshly built image came up
# without SSH.
systemctl enable sshd.service

# --- users: Android's network groups (paranoid network, firstboot.sh) and Steam's user ----------------------
sh "$D/firstboot.sh"
for g in render video audio input wheel; do getent group $g >/dev/null || groupadd -r $g; done
if ! getent passwd steamos >/dev/null; then
	useradd -m -u 1000 -U -G wheel,video,audio,input,render,aid_inet,aid_net_raw -s /bin/bash steamos
	say "user steamos (1000)"
fi

# --- pieces installed by hand on the development headset ----------------------------------------------------
# our prebuilt libraries and the GTK2 libs for SteamVR live in /usr/local/lib, which
# Arch's loader does not search by default
echo /usr/local/lib > /etc/ld.so.conf.d/usr-local.conf
ldconfig
install -Dm755 "$D/holo-android-blobs.sh" /usr/local/sbin/holo-android-blobs
install -Dm755 "$D/holo-android-modem.sh" /usr/local/sbin/holo-android-modem
install -Dm644 "$T/mkproparea.py" /usr/local/lib/holo/mkproparea.py
install -Dm644 "$D/fakelogd.py" /usr/local/lib/holo/fakelogd.py
# Adreno Vulkan driver overrides (docs/adreno-vk-extensions.md), read from Android's data path
install -Dm644 "$D/qgl_config.txt" /data/vendor/gpu/qgl_config.txt
cat > $U/holo-android-blobs.service <<'EOF'
[Unit]
Description=Meta's Android blobs for native Holo (read-only mounts, firmware path, property area)
DefaultDependencies=no
After=local-fs.target systemd-udevd.service
Before=sysinit.target

[Service]
Type=oneshot
RemainAfterExit=yes
ExecStart=/usr/local/sbin/holo-android-blobs

[Install]
WantedBy=sysinit.target
EOF
cat > $U/fakelogd.service <<'EOF'
[Unit]
Description=liblog receiver for the Android daemons (logd stand-in, to the journal)
After=holo-android-blobs.service
Before=android-hwservicemanager.service

[Service]
ExecStart=/usr/bin/python3 -u /usr/local/lib/holo/fakelogd.py
Restart=always

[Install]
WantedBy=multi-user.target
EOF
systemctl enable holo-android-blobs.service fakelogd.service
# pacman keeps every package it downloads (1.2 GB on the development headset after a few installs, 2026-11-16):
# updates (holo-update.sh) do not use that cache, so it is emptied after each transaction
mkdir -p /etc/pacman.d/hooks
cat > /etc/pacman.d/hooks/zz-quest1-clean-cache.hook <<'EOF'
[Trigger]
Operation = Install
Operation = Upgrade
Type = Package
Target = *

[Action]
Description = Removing the downloaded packages (Quest 1: little storage, install-image.sh)
When = PostTransaction
Exec = /usr/bin/find /var/cache/pacman/pkg -maxdepth 1 -type f ( -name *.pkg.tar* -o -name *.sig ) -delete
EOF

# --- our scripts, in dependency order ------------------------------------------------------------------------
cd "$D"
sh holo-identity.sh install
sh holo-wifi.sh install
sh holo-android-hals.sh
sh holo-android-modem.sh install
sh holo-android-tracking.sh install
# Meta's 6DoF tracking (and with it the controllers) from the first boot: without this file Monado falls back
# to its 3DoF SyncBoss IMU and Meta's stack never starts. The development headset got it from a hand-run
# `holo-android-tracking meta-on`.
[ -f /etc/quest1-tracking ] || echo meta > /etc/quest1-tracking
sh holo-monado.sh
sh holo-audio.sh install
systemctl enable holo-audio.service
sh holo-steam-session.sh install
# The Steam Frame's first-boot setup (controllers, language, time zone, Wi-Fi, update) at the first start: Steam shows
# it only on a "factory image", one with this file (Plat_IsSteamOS3FactoryImage), as the Frame ships. Without it a
# fresh install went straight to Steam's login, which can't work offline (second outside install, 2026-11-21).
# q1-oobe-done (holo-steam-session.sh) removes it once the setup is done, as the Frame's day-one update does.
[ -e /home/steamos/.steam/registry.vdf ] || touch /etc/steamos-oobe-image
# Nothing on a Quest 1 keeps the time of day for us, and a system that never had a network starts at the date systemd was
# built, months ago: until the time comes over the network, every secure connection fails ("certificate is not yet valid"), for
# ~30 s right after the Wi-Fi is set up (2026-12-22, a fresh install). systemd takes this file's date if it is later.
touch /usr/lib/clock-epoch
# Holo's root comes with a hardware database compiled in /etc, which makes the first start compile it again: 14 s, udev and all that waits
# for a disk held up (2026-12-23). The packages keep a whole one in /usr. One is only made in /etc for rules somebody adds there.
rm -f /etc/udev/hwdb.bin
sh holo-frame-mode.sh install
sh holo-passthrough.sh install
sh holo-locale.sh install
sh holo-perf.sh
sh holo-cpuset.sh
sh holo-battery.sh install
sh holo-chargesound.sh install
sh holo-frame-perf.sh install
sh holo-pairing.sh install
sh holo-wmr.sh install
sh holo-hands.sh install
sh holo-qam.sh install
sh holo-bluetooth.sh install
sh holo-desktop.sh install
sh holo-freedreno.sh install
sh holo-flatpak-gpu.sh install
sh holo-bootsplash.sh install
sh holo-logs.sh install
sh holo-update.sh install
sh holo-pc-access.sh install
# Encore, when the archive of our binaries has it (tools/build-native.sh, ENCORE=): a build by hand may be without
if [ -x /usr/local/lib/encore/encore-engine ]; then sh holo-encore.sh install; fi
# the PC versions of the same store's games, in the same window
if [ -x /usr/local/lib/encore/encore-cli ] && [ -x /usr/local/lib/metapc/metapc-run ]; then sh holo-metapc.sh install; fi

# --- the SteamVR driver: registered for steamos like `vrpathreg adddriver` does ------------------------------
H=/home/steamos/.config/openvr
if [ ! -f $H/openvrpaths.vrpath ]; then
	mkdir -p $H
	cat > $H/openvrpaths.vrpath <<'EOF'
{
	"config" : [ "/home/steamos/.local/share/Steam/config" ],
	"external_drivers" : [ "/opt/quest1-steamvr/quest1" ],
	"jsonid" : "vrpathreg",
	"log" : [ "/home/steamos/.local/share/Steam/logs" ],
	"runtime" : [ "/opt/steamvr" ],
	"version" : 1
}
EOF
	chown -R 1000:1000 /home/steamos/.config
fi
say "done"
