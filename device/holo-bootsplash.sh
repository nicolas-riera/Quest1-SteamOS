#!/bin/sh
# Boot animation like the Steam Frame's: Steam's own Frame startup movie (steamframe_startup_450x450.webm,
# in the user's Steam install: nothing of Valve's is shipped here), drawn straight on the panels, with
# its sound, before Monado and SteamVR take the display.
# Run as root: sh holo-bootsplash.sh install <dir with q1splash.c and inc/ (kernel uapi msm_mdp_ext.h)>
#             sh holo-bootsplash.sh install    (q1splash already built: tools/build-native.sh)
#  - packages: GStreamer's VP9 (libvpx) and Matroska plugins
#  - /usr/local/lib/q1splash/q1splash: built from src/q1splash/q1splash.c
#  - /usr/local/sbin/q1splash-play, quest1-bootsplash.service (enabled), Monado starts at the first frame.
#    The last frame stays lit until SteamVR shows its first one (Monado takes the panels over). Meanwhile
#    the panels go off while the headset is not worn and come back with the logo (/run/quest1-splash-off)
#  - quest1-bootlogo.service (enabled, /usr/local/lib/q1splash/q1logo): at sysinit, the animation's first frame (the
#    Steam Frame logo, kept by q1splash in /var/cache/q1splash/first.rgba) replaces the bootloader's last frame,
#    until q1splash takes over (holo-panel-off.service blanked the panels there until 2026-12-05)
# Before Steam has been installed (first boot) there is no movie and nothing is shown.
set -e
[ "$1" = install ] && { [ -f "$2/q1splash.c" ] || [ -x /usr/local/lib/q1splash/q1splash ]; } ||
	{ echo "usage: $0 install <q1splash source dir>" >&2; exit 2; }
P="gst-plugins-base gst-plugins-good libvpx libpulse python"
pacman -Q $P >/dev/null 2>&1 || pacman -S --noconfirm --needed $P

# The bootloader's frame (Meta's logo) is replaced at sysinit by the animation's first frame, the Steam Frame logo,
# where the animation starts, until q1splash plays the rest (src/q1splash/q1logo.c; 2026-12-05). Until then
# holo-panel-off.service blanked the panels there (no burn-in of the bootloader's frame): black until the animation.
# q1logo still blanks them when no frame is cached yet (the first boot) or no animation comes in 90 s.
systemctl disable holo-panel-off.service 2>/dev/null || true
rm -f /etc/systemd/system/holo-panel-off.service
cat > /etc/systemd/system/quest1-bootlogo.service <<'EOF'
[Unit]
Description=Steam Frame logo on the panels from early in the boot, until the boot animation (q1logo)
DefaultDependencies=no
# the boot image's initramfs started it already, earlier (initrd/init)
ConditionPathExists=!/run/quest1-bootlogo-early
After=systemd-udevd.service
[Service]
Type=simple
ExecStart=/usr/local/lib/q1splash/q1logo /var/cache/q1splash/first.rgba 450 450
[Install]
WantedBy=sysinit.target
EOF
systemctl enable quest1-bootlogo.service

mkdir -p /usr/local/lib/q1splash
[ -n "$2" ] && cd "$2" && gcc -O2 -Wall -o /usr/local/lib/q1splash/q1splash q1splash.c -Iinc -I/opt/hybris/include -L/opt/hybris/lib \
	-Wl,-rpath,/opt/hybris/lib -lhybris-common && gcc -O2 -Wall -o /usr/local/lib/q1splash/q1logo q1logo.c -Iinc

# GStreamer here only sees the plugins the movie needs, with a registry of its own: scanning all of them opened the
# video nodes (video4linux2 plugin), and the venus decoder's open waits for its firmware, which comes ~60 s into the
# boot; the unit timed out at 30 s before the scan could write its registry, so every boot scanned again and showed
# nothing (2026-11-11: "0 frames shown").
G=/usr/local/lib/q1splash/gst-plugins
rm -rf $G; mkdir -p $G /var/cache/q1splash
for p in coreelements matroska vpx videoconvertscale opus audioconvert audioresample; do
	ln -s /usr/lib/gstreamer-1.0/libgst$p.so $G/
done

cat > /usr/local/sbin/q1splash-play <<'EOF'
#!/bin/bash
# Audio and video run on the same movie clock. Keep draining PCM while the session
# starts so late audio joins the current frame instead of replaying the intro.
export GST_PLUGIN_SYSTEM_PATH_1_0=/usr/local/lib/q1splash/gst-plugins GST_PLUGIN_PATH_1_0= \
	GST_REGISTRY_1_0=/var/cache/q1splash/registry.bin # (holo-bootsplash.sh: no scan of the video nodes)
M=/home/steamos/.local/share/Steam/steamui/movies/steamframe_startup_450x450.webm
[ -f "$M" ] || { echo "q1splash-play: no $M (Steam not installed yet)"; systemd-notify --ready; exit 0; }
sound() {
	# Drain whole stereo samples without buffering an intro for late playback.
	# Keep the pipe open even if PipeWire restarts or rejects the connection.
	python3 -c '
import os, stat, subprocess
path = "/run/user/1000/pulse/native"
while True:
    try:
        if os.path.exists("/run/quest1-audio-ready") and stat.S_ISSOCK(os.stat(path).st_mode):
            break
    except FileNotFoundError:
        pass
    if not os.read(0, 3840):
        raise SystemExit
try:
    subprocess.run(["pacat", "--playback", "--server=unix:" + path,
                    "--format=s16le", "--channels=2", "--rate=48000",
                    "--latency-msec=30"], timeout=15)
except (OSError, subprocess.TimeoutExpired):
    pass
while os.read(0, 3840):
    pass'
}
# Bound playback even after READY, when TimeoutStartSec no longer applies.
timeout -k 2 15 gst-launch-1.0 -q filesrc location="$M" ! matroskademux name=d \
	d. ! queue ! vp9dec ! videoconvert ! video/x-raw,format=RGBA ! fdsink fd=1 sync=true \
	d. ! queue ! opusdec ! audioconvert ! audioresample ! audio/x-raw,format=S16LE,channels=2,rate=48000 ! \
	identity sync=true ! queue leaky=downstream max-size-buffers=3 ! fdsink fd=3 sync=false async=false 3> >(sound >&2) |
	LD_PRELOAD=/opt/hybris/lib/libbionictls.so /usr/local/lib/q1splash/q1splash 450 450 ||
	systemd-notify --ready
EOF
chmod 755 /usr/local/sbin/q1splash-play

cat > /etc/systemd/system/quest1-bootsplash.service <<'EOF'
[Unit]
Description=Boot animation on the panels (the Steam Frame's startup movie)
# Only the panel buffers gate the picture.
After=android-gralloc.service
Wants=android-gralloc.service
Before=monado.service

# Ready after the first committed movie frame, with the handoff lock held.
[Service]
Type=notify
NotifyAccess=all
ExecStart=/usr/local/sbin/q1splash-play
TimeoutStartSec=30

[Install]
WantedBy=multi-user.target
EOF

# Monado initializes during playback and takes the lock before its first panel commit.
mkdir -p /etc/systemd/system/monado.service.d
cat > /etc/systemd/system/monado.service.d/quest1-bootsplash.conf <<'EOF'
[Unit]
After=quest1-bootsplash.service
EOF

systemctl daemon-reload
systemctl enable quest1-bootsplash.service
echo "holo-bootsplash: installed; the animation plays at the next boot (test now: systemctl stop monado first)"
