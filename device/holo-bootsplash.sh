#!/bin/sh
# Boot animation like the Steam Frame's: Steam's own Frame startup movie (steamframe_startup_450x450.webm,
# in the user's Steam install: nothing of Valve's is shipped here), drawn straight on the panels, with
# its sound, before Monado and SteamVR take the display.
# Run as root: sh holo-bootsplash.sh install <dir with q1splash.c and inc/ (kernel uapi msm_mdp_ext.h)>
#             sh holo-bootsplash.sh install    (q1splash already built: tools/build-native.sh)
#  - packages: GStreamer's VP9 (libvpx) and Matroska plugins
#  - /usr/local/lib/q1splash/q1splash: built from src/q1splash/q1splash.c
#  - /usr/local/sbin/q1splash-play, quest1-bootsplash.service (enabled), monado.service waits for the movie's
#    end; its last frame stays lit until SteamVR shows its first one (Monado takes the panels over). Meanwhile
#    the panels go off while the headset is not worn and come back with the logo (/run/quest1-splash-off)
#  - quest1-bootlogo.service (enabled, /usr/local/lib/q1splash/q1logo): at sysinit, the animation's first frame (the
#    Steam Frame logo, kept by q1splash in /var/cache/q1splash/first.rgba) replaces the bootloader's last frame,
#    until q1splash takes over (holo-panel-off.service blanked the panels there until 2026-12-05)
# Before Steam has been installed (first boot) there is no movie and nothing is shown.
set -e
[ "$1" = install ] && { [ -f "$2/q1splash.c" ] || [ -x /usr/local/lib/q1splash/q1splash ]; } ||
	{ echo "usage: $0 install <q1splash source dir>" >&2; exit 2; }
P="gst-plugins-base gst-plugins-good libvpx"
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
for p in coreelements matroska vpx videoconvertscale opus audioconvert audioresample pulseaudio; do
	ln -s /usr/lib/gstreamer-1.0/libgst$p.so $G/
done

cat > /usr/local/sbin/q1splash-play <<'EOF'
#!/bin/sh
# Plays the Steam Frame's startup movie on the panels (q1splash), its sound on PipeWire when the user
# session is up. One pipeline, so one clock and one latency for picture and sound (2026-12-05, user: the sound came
# late, its first click and its end after the picture's; it was a second pipeline then, started on its own clock and
# played its sink's latency late). A sound sink that is not ready must not hold the picture (2026-11-09: the ADSP's
# card came up late, the pipeline waited before its first frame, "0 frames shown", the unit timed out): the sink does
# not take part in the start (async=false), the clock is the system's (provide-clock=false: it runs without the
# sink), and its queue drops rather than blocks the demuxer (leaky).
export GST_PLUGIN_SYSTEM_PATH_1_0=/usr/local/lib/q1splash/gst-plugins GST_PLUGIN_PATH_1_0= \
	GST_REGISTRY_1_0=/var/cache/q1splash/registry.bin # (holo-bootsplash.sh: no scan of the video nodes)
M=/home/steamos/.local/share/Steam/steamui/movies/steamframe_startup_450x450.webm
[ -f "$M" ] || { echo "q1splash-play: no $M (Steam not installed yet)"; systemd-notify --ready; exit 0; }
P=/run/user/1000/pulse/native
for i in $(seq 1 20); do [ -S $P ] && break; sleep 0.25; done
SOUND=
[ -S $P ] && SOUND="d. ! queue leaky=downstream max-size-time=2000000000 ! opusdec ! audioconvert ! audioresample !
	pulsesink server=unix:$P async=false provide-clock=false"
gst-launch-1.0 -q filesrc location="$M" ! matroskademux name=d d. ! queue ! vp9dec ! videoconvert ! \
	video/x-raw,format=RGBA ! fdsink fd=1 sync=true $SOUND |
	LD_PRELOAD=/opt/hybris/lib/libbionictls.so /usr/local/lib/q1splash/q1splash 450 450 ||
	systemd-notify --ready # nothing shown: Monado must not wait for the timeout
EOF
chmod 755 /usr/local/sbin/q1splash-play

cat > /etc/systemd/system/quest1-bootsplash.service <<'EOF'
[Unit]
Description=Boot animation on the panels (the Steam Frame's startup movie)
# gralloc for the panel buffers, the ADSP and PipeWire for the sound
After=android-gralloc.service holo-audio.service user@1000.service
Wants=android-gralloc.service
Before=monado.service

# ready when the movie is over: q1splash then keeps its last frame on the panels until Monado takes them over
# at SteamVR's first frame (/run/quest1-splash-hold, src/q1splash/q1splash.c)
[Service]
Type=notify
NotifyAccess=all
ExecStart=/usr/local/sbin/q1splash-play
TimeoutStartSec=30

[Install]
WantedBy=multi-user.target
EOF

# one committer on /dev/fb0: Monado starts once the animation is over
mkdir -p /etc/systemd/system/monado.service.d
cat > /etc/systemd/system/monado.service.d/quest1-bootsplash.conf <<'EOF'
[Unit]
After=quest1-bootsplash.service
EOF

systemctl daemon-reload
systemctl enable quest1-bootsplash.service
echo "holo-bootsplash: installed; the animation plays at the next boot (test now: systemctl stop monado first)"
