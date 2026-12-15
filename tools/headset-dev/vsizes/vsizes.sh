#!/bin/sh
# vsizes.sh [SECONDS]: Chromium (the Flatpak, on Steam's display :1) plays hardware-decoded H264 videos of five sizes
# in turn, each in a new element, so a new decoder and new NV12 imports each time (issue #82: the layer's NV12 model
# cache filled up and every later size failed, a white page). Counts the layer's failed imports and Chromium's GPU
# process restarts; both must be 0. Run as root on the headset, from this directory (needs ffmpeg with libx264 there).
D=${1:-60}
H=$(cd "$(dirname "$0")" && pwd)
W=/home/steamos/q1vsizes
mkdir -p $W && cp "$H/index.html" $W/
for s in 1920x1080 1280x720 720x720 640x360 480x600; do
	[ -f $W/v$s.mp4 ] || nice -n 19 ffmpeg -hide_banner -loglevel error -y -f lavfi -i "testsrc2=size=$s:rate=30:duration=4" \
		-c:v libx264 -profile:v main -pix_fmt yuv420p -movflags +faststart $W/v$s.mp4
done
chown -R steamos:steamos $W
cd $W
runuser -u steamos -- timeout $((D + 20)) python3 -m http.server 8099 --bind 127.0.0.1 >/dev/null 2>&1 &
HP=$!
sleep 1
L=/tmp/q1vsizes-chromium.log
runuser -u steamos -- env DISPLAY=:1 XDG_RUNTIME_DIR=/run/user/1000 DBUS_SESSION_BUS_ADDRESS=unix:path=/run/user/1000/bus \
	FLATPAK_BWRAP=/usr/local/libexec/quest1-bwrap timeout $D flatpak run org.chromium.Chromium http://127.0.0.1:8099/index.html >$L 2>&1 &
CP=$!
wait $CP
kill $HP 2>/dev/null
echo "decoder sessions: $(grep -c 'decoder: bitstream: H264' $L)"
echo "failed imports: $(grep -c "gralloc's are" $L)"
echo "GPU process restarts: $(grep -c 'Restarting GPU process' $L)"
rm -rf $W $L
