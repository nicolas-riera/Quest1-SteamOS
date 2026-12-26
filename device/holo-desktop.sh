#!/bin/sh
# Desktop mode, as on the Steam Frame: Steam's "+" menu entry "Desktop" (X-Steam-Special=Desktop, from the Frame's
# steamdeck-kde-presets, copied out of the Frame image by installer/parts.py with the rest of that package:
# Vapor look-and-feel, SteamOS wallpapers, the NoDisplay entries that keep developer tools out of the "+" menu)
# runs steamos-nested-desktop, a nested KDE Plasma (Wayland). docs/desktop.md.
#  - /usr/local/bin/steamos-nested-desktop: the Frame's script, with q1desktop (built by tools/build-native.sh)
#    and an Xvfb in gamescope's place;
#  - the look-and-feel the Frame's steamos-set-plasma-theme sets (it checks for vrdevice_path, Frame only):
#    com.valve.vapor.deck.desktop, i.e. dark Vapor colours, the SteamOS wallpaper, the Steam Deck logo on the
#    application launcher (applied by Plasma to a new user's desktop).
# Run as root: sh holo-desktop.sh install
set -e
[ "$1" = install ] || { echo "usage: $0 install" >&2; exit 2; }
D=$(cd "$(dirname "$0")" && pwd)

install -Dm755 "$D/steamos-nested-desktop" /usr/local/bin/steamos-nested-desktop
[ -x /usr/local/bin/q1desktop ] || echo "holo-desktop: /usr/local/bin/q1desktop missing (tools/build-native.sh)" >&2

# kwin gives its fake input interface, by which q1desktop types what SteamVR's keyboard sends (kwin_keys.h), to the
# program that a desktop entry names.
cat > /usr/share/applications/quest1-desktop-input.desktop <<'EOF'
[Desktop Entry]
Type=Application
Name=SteamVR's keyboard in the desktop
Exec=/usr/local/bin/q1desktop
NoDisplay=true
X-KDE-Wayland-Interfaces=org_kde_kwin_fake_input
EOF
# kwin types what its layout has a key for: spare keys give every layout the characters of all the others (quest1-xkb.py).
# System-wide: the user's own ~/.config/kxkbrc holds the layout (from Steam's language, or KDE's settings).
python3 "$D/quest1-xkb.py" /etc/xkb
kwriteconfig6 --file /etc/xdg/kxkbrc --group Layout --key Options quest1:spare
kwriteconfig6 --file /etc/xdg/kxkbrc --group Layout --key ResetOldOptions true

if [ -d /usr/share/plasma/look-and-feel/com.valve.vapor.deck.desktop ]; then
	kwriteconfig6 --file /etc/xdg/kdeglobals --group KDE --key LookAndFeelPackage "com.valve.vapor.deck.desktop"
else
	echo "holo-desktop: the Frame's KDE presets are missing (installer frame step)" >&2
fi

# Installs from Discover run as system services (flatpak's helper, PackageKit), outside the desktop's nice 10
# (steamos-nested-desktop): they yield the CPUs and the disk to the VR stack too (an install took vrcompositor down
# to 50-55 fps, 2026-11-09).
for u in flatpak-system-helper packagekit; do
	install -d /etc/systemd/system/$u.service.d
	printf '[Service]\nNice=10\nIOSchedulingClass=idle\n' > /etc/systemd/system/$u.service.d/quest1-background.conf
done

# Memory: the desktop starts on top of SteamVR and Steam (3.8 GB of RAM, ~0.5 GB available with a stream running).
# Starting it took MemAvailable from 1.1 GB to 0.23 GB, kswapd to 66 % and the load to 20 (2026-11-16 19:22, the user
# saw the stream flash and tremble, and the whole headset froze once with Discover open). Measured with a stream
# running (2026-11-16 22:42): the desktop takes ~0.75 GB (plasmashell 0.3 GB), the load goes from ~11 to 18 while it
# starts and settles at ~13. Background services the headset does without: Baloo's file indexer (it reads the whole
# home, Steam's 4 GB included), Discover's update notifier (it refreshes the repositories' metadata in the background;
# the system is updated from images, apps from Discover when opened), ibus (input methods for Chinese, Japanese,
# Korean...: ~80 MB with its panel; typing goes through the SteamVR keyboard) and kaccess (keyboard accessibility,
# 40 MB). Plasma's search and Dolphin still find files by name without the index. To get one back: remove "Hidden=true" from its file in
# /etc/xdg/autostart. (Not in the user's own folder, as until 2026-12-24: a file deleted there came back with each update.)
kwriteconfig6 --file /etc/xdg/baloofilerc --group "Basic Settings" --key "Indexing-Enabled" false
install -d /etc/xdg/autostart
for a in org.kde.discover.notifier ibus kaccess; do
	printf '[Desktop Entry]\nType=Application\nName=%s (off: holo-desktop.sh)\nHidden=true\n' $a \
		> /etc/xdg/autostart/$a.desktop
done

# Flatpak apps (Chromium from Steam's "Install Chromium", Discover installs): flatpak's bwrap options
# --disable-userns/--assert-userns-disabled need /proc/sys/user/max_user_namespaces (Linux 4.9+), so every app
# failed to start. quest1-bwrap drops them; FLATPAK_BWRAP points flatpak at it for system services (Steam, and the
# desktop it starts), user units and shells.
install -Dm755 "$D/quest1-bwrap" /usr/local/libexec/quest1-bwrap
install -d /etc/systemd/system.conf.d /etc/environment.d /etc/profile.d
printf '[Manager]\nDefaultEnvironment=FLATPAK_BWRAP=/usr/local/libexec/quest1-bwrap\n' \
	> /etc/systemd/system.conf.d/quest1-flatpak-bwrap.conf
echo FLATPAK_BWRAP=/usr/local/libexec/quest1-bwrap > /etc/environment.d/quest1-flatpak-bwrap.conf
echo 'export FLATPAK_BWRAP=/usr/local/libexec/quest1-bwrap' > /etc/profile.d/quest1-flatpak-bwrap.sh

# KDE apps listing processes (System Monitor) crash in libksysguard's GPU plugin when drmGetDevices2 fails, which it
# does when /dev/dri is missing (no DRM here: fbdev + KGSL). An empty /dev/dri makes it return no device.
echo 'd /dev/dri 0755 root root -' > /etc/tmpfiles.d/quest1-dev-dri.conf
systemd-tmpfiles --create /etc/tmpfiles.d/quest1-dev-dri.conf 2>/dev/null || true

# System Monitor's GPU sensors: ksystemstats' GPU plugin only knows DRM GPUs, so ours (src/ksysgpu, kgsl's sysfs;
# built by tools/build-native.sh) has its id in /usr/local/lib/qt6/plugins and ksystemstats looks there first
[ -f /usr/local/lib/qt6/plugins/ksystemstats/ksystemstats_plugin_gpu.so ] ||
	echo "holo-desktop: the GPU sensor plugin is missing (tools/build-native.sh)" >&2
install -d /etc/systemd/user/plasma-ksystemstats.service.d
printf '[Service]\nEnvironment=QT_PLUGIN_PATH=/usr/local/lib/qt6/plugins\n' \
	> /etc/systemd/user/plasma-ksystemstats.service.d/quest1-gpu.conf

# USB drives (2026-12-05: an exFAT key was seen but "could not be mounted"). Linux 4.4 has no exFAT (5.7) nor NTFS (ntfs3,
# 5.15) driver: FUSE ones, fuse-exfat and ntfs-3g (built by tools/build-native.sh), as the helpers mount -t exfat/ntfs
# runs, which is how udisks (Dolphin, Steam) mounts them. fuse3 comes with flatpak.
for h in exfat:/usr/local/sbin/mount.exfat-fuse ntfs:/usr/local/bin/ntfs-3g ntfs-3g:/usr/local/bin/ntfs-3g; do
	[ -x "${h#*:}" ] && ln -sfn "${h#*:}" /usr/bin/mount.${h%%:*} ||
		echo "holo-desktop: ${h#*:} missing (tools/build-native.sh)" >&2
done
# The desktop and Steam run without a logind seat session (the desktop is nested under SteamVR), so polkit never sees
# steamos as an active local user and udisks refused every drive ("Not authorized"), whatever its file system.
# steamos mounts, unmounts, ejects and powers off removable drives without a password, as the Deck's user does. Not
# filesystem-mount-system: the headset's own storage (Meta's partitions, HintSystem) stays out of reach.
install -d /etc/polkit-1/rules.d
cat > /etc/polkit-1/rules.d/50-quest1-removable.rules <<'EOF'
// Quest 1 (device/holo-desktop.sh): removable drives for steamos, which has no active seat session
polkit.addRule(function (action, subject) {
	if (subject.user == "steamos" && [
		"org.freedesktop.udisks2.filesystem-mount",
		"org.freedesktop.udisks2.filesystem-mount-other-seat",
		"org.freedesktop.udisks2.filesystem-unmount-others",
		"org.freedesktop.udisks2.eject-media",
		"org.freedesktop.udisks2.eject-media-other-seat",
		"org.freedesktop.udisks2.power-off-drive",
		"org.freedesktop.udisks2.power-off-drive-other-seat"
	].indexOf(action.id) >= 0)
		return polkit.Result.YES;
});
EOF

# Apps Steam starts from its "+" menu run on Steam's X display (:1), which Remote Play streams: q1apps (built by
# tools/build-native.sh) covers it and shows each app in its own dashboard overlay, gamescope's part on the Frame
[ -x /usr/local/bin/q1apps ] || echo "holo-desktop: /usr/local/bin/q1apps missing (tools/build-native.sh)" >&2
cat > /usr/local/sbin/q1-wait-dashboard <<'EOF'
#!/usr/bin/python3
"""Wait for Valve's dashboard only when SteamVR can actually launch it."""
import json
import subprocess
import time
from pathlib import Path

UNIT = "quest1-frame-dashboard.service"


def disabled():
    # Both switches off: SteamVR neither shows the dashboard nor opens it from an app launch.
    # The unit still runs vrdashboard while it is up, so skip the wait only when that unit is
    # gone too. Never infer this from a missing process, which also happens during a normal
    # dashboard start; an answer we cannot read keeps the wait.
    settings = Path.home() / ".local/share/Steam/config/steamvr.vrsettings"
    try:
        config = json.loads(settings.read_text(encoding="utf-8"))
        both = (config["dashboard"]["enableDashboard"] is False
                and config["steamvr"]["startDashboardFromAppLaunch"] is False)
    except (OSError, ValueError, KeyError, TypeError):
        return False
    if not both:
        return False
    try:
        r = subprocess.run(["systemctl", "show", "-p", "ActiveState", "--value", UNIT],
                           capture_output=True, text=True, timeout=10)
        return r.returncode == 0 and r.stdout.strip() in ("inactive", "failed")
    except (OSError, subprocess.SubprocessError):
        return False


if __name__ == "__main__" and not disabled():
    for _ in range(30):
        if subprocess.run(["pgrep", "-u", "steamos", "-x", "vrdashboard"],
                          stdout=subprocess.DEVNULL).returncode == 0:
            break
        time.sleep(2)
EOF
chmod 755 /usr/local/sbin/q1-wait-dashboard

cat > /etc/systemd/system/quest1-apps.service <<'EOF'
[Unit]
Description=Apps started by Steam, each in its own SteamVR dashboard overlay (q1apps)
Requires=quest1-steamvr.service
After=quest1-steamvr.service quest1-vrsession.service xvfb.service
PartOf=quest1-steamvr.service

[Service]
User=steamos
Environment=HOME=/home/steamos USER=steamos XDG_RUNTIME_DIR=/run/user/1000 DISPLAY=:1
Environment=DBUS_SESSION_BUS_ADDRESS=unix:path=/run/user/1000/bus
# Vulkan on the Adreno, as SteamVR's own clients
Environment=LD_PRELOAD=/opt/hybris/lib/libbionictls.so
Environment=LD_LIBRARY_PATH=/usr/local/lib/quest1-vk-steam:/opt/hybris/lib QUEST1_STEAMVR_COMPAT=1
Nice=5
ExecStartPre=/bin/sh -c 'for i in $(seq 1 120); do pgrep -u steamos -x vrcompositor >/dev/null && exit 0; sleep 0.5; done; exit 1'
# An overlay client that connects while no vrdashboard runs starts one itself, in its own cgroup (docs/passthrough.md):
# q1apps then held SteamVR's dashboard, and the dashboard bar was gone each time q1apps exited after its last app
# (2026-12-12). Wait for quest1-frame-dashboard's vrdashboard first (60 s at most, then start anyway).
ExecStartPre=/usr/local/sbin/q1-wait-dashboard
ExecStart=/usr/local/bin/q1apps
# also when q1apps exits on purpose: 5 s after the last app closed, so that SteamVR destroys its parked overlays
Restart=always
RestartSec=5

[Install]
WantedBy=quest1-steamvr.service
EOF

# fastfetch's system-wide settings (2026-12-24; the program is in our archive, tools/build-native.sh). Its own detection
# named the SoC's board as the host, "mtp" as the CPU and llvmpipe as the GPU (no DRM here: it asked OpenGL, Mesa's).
# The three are written out, so no graphics API is started. A user's ~/.config/fastfetch/config.jsonc comes first.
mkdir -p /etc/fastfetch
cat > /etc/fastfetch/config.jsonc <<'EOF'
{
  "modules": [
    "title", "separator", "os",
    { "type": "custom", "key": "Host", "format": "Oculus Quest" },
    "kernel", "uptime", "packages", "shell", "display", "de", "wm", "wmtheme", "theme", "icons", "font", "cursor",
    "terminal", "terminalfont",
    { "type": "cpu", "format": "Qualcomm Snapdragon 835 ({core-types}) @ {freq-max}" },
    { "type": "custom", "key": "GPU", "format": "Qualcomm Adreno 540" },
    "memory", "swap", "disk", "localip", "battery", "poweradapter", "locale", "break", "colors"
  ]
}
EOF

systemctl daemon-reload 2>/dev/null || true
systemctl enable quest1-apps.service 2>/dev/null || true
