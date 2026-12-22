#!/bin/sh
# Boot animation like the Steam Frame's, drawn straight on the panels with its sound, before Monado and SteamVR take
# the display: ours, src/q1splash/quest1-boot_450x450.webm (2026-12-21, tools/bootanim/make_bootanim.py), Meta's logo
# as Horizon OS shows it at boot, erased into the ball that starts the Steam Frame's startup movie (in the repository
# with the user's approval, AGENTS.md section 3). Steam's own movie (steamframe_startup_450x450.webm) if ours is missing.
# Run as root: sh holo-bootsplash.sh install <dir with q1splash.c and inc/ (kernel uapi msm_mdp_ext.h)>
#             sh holo-bootsplash.sh install    (q1splash already built: tools/build-native.sh)
#  - packages: GStreamer's VP9 (libvpx) and Matroska plugins
#  - /usr/local/lib/q1splash/q1splash: built from src/q1splash/q1splash.c
#  - /usr/local/sbin/q1splash-play, quest1-bootsplash.service (enabled), Monado starts at the first frame.
#    The last frame stays lit until SteamVR shows its first one (Monado takes the panels over). Meanwhile
#    the panels go off while the headset is not worn and come back with the logo (/run/quest1-splash-off)
#  - quest1-bootlogo.service (enabled, /usr/local/lib/q1splash/q1logo): at sysinit, the animation's first frame (the
#    Meta logo, kept by q1splash in /var/cache/q1splash/first.rgba) replaces the bootloader's last frame,
#    until q1splash takes over (holo-panel-off.service blanked the panels there until 2026-12-05)
set -e
# the animation, beside this script in the repository (the installer shows the whole tree to the scripts, a version keeps src/ too)
A=$(cd "$(dirname "$0")" && pwd)/../src/q1splash/quest1-boot_450x450.webm
[ "$1" = install ] && { [ -f "$2/q1splash.c" ] || [ -x /usr/local/lib/q1splash/q1splash ]; } ||
	{ echo "usage: $0 install <q1splash source dir>" >&2; exit 2; }
P="gst-plugins-base gst-plugins-good libvpx libpulse"
pacman -Q $P >/dev/null 2>&1 || pacman -S --noconfirm --needed $P

# The bootloader's frame is replaced at sysinit by the animation's first frame (Meta's logo since 2026-12-21; the
# Steam Frame logo before), where the animation starts, until q1splash plays the rest (src/q1splash/q1logo.c; 2026-12-05). Until then
# holo-panel-off.service blanked the panels there (no burn-in of the bootloader's frame): black until the animation.
# q1logo still blanks them when no frame is cached yet (the first boot) or no animation comes in 90 s.
systemctl disable holo-panel-off.service 2>/dev/null || true
rm -f /etc/systemd/system/holo-panel-off.service
cat > /etc/systemd/system/quest1-bootlogo.service <<'EOF'
[Unit]
Description=The boot animation's first frame on the panels from early in the boot, until the animation (q1logo)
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
# From the sources (src/q1splash of a repository checkout): the display driver's headers are Monado's (<linux/msm_mdp*.h>);
# an "inc" folder beside them (tools/build-native.sh's layout) wins. Before 2026-12-21 only "inc" was searched, which the
# repository has not: the build failed.
if [ -n "$2" ]; then
	I="-I$2/inc -I$2/../monado/src/xrt/compositor/main/msm"
	gcc -O2 -Wall -o /usr/local/lib/q1splash/q1splash.new "$2/q1splash.c" $I -I/opt/hybris/include -L/opt/hybris/lib \
		-Wl,-rpath,/opt/hybris/lib -lhybris-common && mv /usr/local/lib/q1splash/q1splash.new /usr/local/lib/q1splash/q1splash
	gcc -O2 -Wall -o /usr/local/lib/q1splash/q1logo.new "$2/q1logo.c" $I && mv /usr/local/lib/q1splash/q1logo.new /usr/local/lib/q1splash/q1logo
fi

# GStreamer here only sees the plugins the movie needs, with a registry of its own: scanning all of them opened the
# video nodes (video4linux2 plugin), and the venus decoder's open waits for its firmware, which comes ~60 s into the
# boot; the unit timed out at 30 s before the scan could write its registry, so every boot scanned again and showed
# nothing (2026-11-11: "0 frames shown").
G=/usr/local/lib/q1splash/gst-plugins
rm -rf $G; mkdir -p $G /var/cache/q1splash
for p in coreelements matroska vpx videoconvertscale opus audioconvert audioresample pulseaudio; do
	ln -s /usr/lib/gstreamer-1.0/libgst$p.so $G/
done

mkdir -p /usr/local/share/q1splash
if [ -f "$A" ]; then
	install -m 644 "$A" /usr/local/share/q1splash/boot.webm.new
	mv /usr/local/share/q1splash/boot.webm.new /usr/local/share/q1splash/boot.webm
	# q1logo shows this movie's first frame from the next boot on, not the one cached from the previous movie (it
	# would show it once more: q1splash only refreshes the cache once it plays). Decoded as q1splash-play does.
	GST_PLUGIN_SYSTEM_PATH_1_0=$G GST_PLUGIN_PATH_1_0= GST_REGISTRY_1_0=/var/cache/q1splash/registry.bin \
		timeout 30 gst-launch-1.0 -q filesrc location=/usr/local/share/q1splash/boot.webm ! matroskademux ! vp9dec ! \
		videoconvert ! video/x-raw,format=RGBA ! fdsink fd=1 2>/dev/null | head -c 810000 > /var/cache/q1splash/first.new || true
	if [ "$(wc -c < /var/cache/q1splash/first.new)" = 810000 ]; then
		mv /var/cache/q1splash/first.new /var/cache/q1splash/first.rgba
	else
		rm -f /var/cache/q1splash/first.new
	fi
fi

cat > /usr/local/sbin/q1splash-play <<'EOF'
#!/bin/bash
export GST_PLUGIN_SYSTEM_PATH_1_0=/usr/local/lib/q1splash/gst-plugins GST_PLUGIN_PATH_1_0= \
	GST_REGISTRY_1_0=/var/cache/q1splash/registry.bin # (holo-bootsplash.sh: no scan of the video nodes)
# a gap in the sound is logged ("Got underflow"), as q1splash logs the frames shown late (2026-12-21); one at the
# movie's end is the sound running out, 20 ms before the last frame
export GST_DEBUG=pulse:2 GST_DEBUG_NO_COLOR=1
# ours (holo-bootsplash.sh), or Steam's own movie
M=/usr/local/share/q1splash/boot.webm
[ -f "$M" ] || M=/home/steamos/.local/share/Steam/steamui/movies/steamframe_startup_450x450.webm
[ -f "$M" ] || { echo "q1splash-play: no $M (Steam not installed yet)"; systemd-notify --ready; exit 0; }
# The socket may exist before the card is up or during the initial PipeWire
# restart. Keep the cached logo visible until the real output can take audio.
P=/run/user/1000/pulse/native
# Run the audio wait on the producer side. q1splash can commit the cached
# logo and release Monado to initialize while the real sink comes up.
play_movie() {
	audio=()
	if timeout -k 1 8 bash -c '
		while :; do
			if [[ -e /run/quest1-audio-ready && -S $1 ]]; then
				sink=$(pactl --server="unix:$1" get-default-sink 2>/dev/null) || sink=
				[[ -n $sink && $sink != auto_null ]] && exit 0
			fi
			sleep 0.1
		done
	' wait-output "$P"; then
		# Preroll both branches together. No samples are discarded during startup.
		audio=(d. ! queue ! opusdec ! audioconvert ! audioresample !
			pulsesink "server=unix:$P" provide-clock=false)
		echo "q1splash-play: audio output ready" >&2
	else
		echo "q1splash-play: no audio output after 8 s, playing silently" >&2
	fi
	# Bound playback even after READY, when TimeoutStartSec no longer applies.
	timeout -k 2 15 gst-launch-1.0 -q filesrc location="$M" ! matroskademux name=d \
		d. ! queue ! vp9dec ! videoconvert ! video/x-raw,format=RGBA ! fdsink fd=1 sync=true "${audio[@]}"
}
play_movie |
	LD_PRELOAD=/opt/hybris/lib/libbionictls.so /usr/local/lib/q1splash/q1splash 450 450 ||
	systemd-notify --ready
EOF
chmod 755 /usr/local/sbin/q1splash-play

cat > /etc/systemd/system/quest1-bootsplash.service <<'EOF'
[Unit]
Description=Boot animation on the panels (Meta's logo into the Steam Frame's startup movie)
# Start the bounded audio wait after gralloc. No unbounded session dependency.
After=android-gralloc.service
Wants=android-gralloc.service
Before=monado.service

# Ready after the cached logo or first decoded frame, with the handoff lock held.
[Service]
Type=notify
NotifyAccess=all
ExecStart=/usr/local/sbin/q1splash-play
TimeoutStartSec=30
# Monado, Steam, SteamVR and the tracking map start during the movie. The kernel's autogroups give each service an
# equal share whatever its nice value, so the decoder, q1splash and the sound were waiting for a CPU: frames shown
# late and gaps in the sound (2026-12-21). Real time, FIFO 2: above every normal thread and q1-hangwatch's scans (1),
# below the audio, tracking, SteamVR and display threads. Nothing here spins: commits wait for the vsync, the waits
# sleep, and playback is bounded (timeout 15 s, then the hold sleeps).
CPUSchedulingPolicy=fifo
CPUSchedulingPriority=2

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
