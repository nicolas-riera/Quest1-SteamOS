#!/bin/sh
# TEST ONLY: how long the room view takes to show after OFF seconds hidden. It switches it as the dashboard's
# button does (the system layer's mailbox, set_camera_roomview_enabled; /tmp/vrmailbox is src/camtap/vrmailbox), then
# takes snapshots from the switch for SEC seconds and prints the mean luma of a patch of each eye in the sky of
# SteamVR's home, away from the dashboard (black: the scene gone, the room not there yet). The images are deleted at
# once (camera images are private). Panels forced on, brightness at the minimum (AGENTS.md section 6).
# usage: [FIRST=1] ptwake.sh "OFF1 OFF2 ..." SEC   (FIRST=1: no activation before the first, e.g. after a restart)
MB=/tmp/vrmailbox; S=/dev/shm/quest1-roomview.shown
U="runuser -u steamos --"
on() { $U env XDG_RUNTIME_DIR=/run/user/1000 timeout 5 $MB vrcompositor_systemlayer "{\"type\":\"set_camera_roomview_enabled\",\"enabled\":$1}" >/dev/null 2>&1; }
lum() { python3 - <<'P'
d=open('/tmp/quest1-snap.ppm','rb').read()
i=d.index(b'255\n')+4; w=2880; px=memoryview(d)[i:]
def m(x0):
    s=n=0
    for y in range(150,450,10):
        for x in range(x0,x0+700,20):
            o=(y*w+x)*3; s+=px[o]+px[o+1]+px[o+2]; n+=3
    return s/n
print('%.1f %.1f' % (m(300),m(1740)))
P
}
snap() { rm -f /tmp/quest1-snap.ppm; $U touch /tmp/quest1-snap; j=0; while [ ! -s /tmp/quest1-snap.ppm ] && [ $j -lt 100 ]; do sleep 0.01; j=$((j+1)); done; }
OFFS=$1; D=${2:-3}
[ -n "$FIRST" ] || { on true; sleep 3; snap; echo "on (steady) $(lum)"; }
for o in $OFFS; do
  on false; sleep 1; snap; echo "off $(lum)"; sleep $((o - 1))
  t0=$(date +%s%N); (on true; echo "  mailbox returned at $(( ($(date +%s%N) - t0) / 1000000 )) ms") &
  echo "after $o s off"
  while [ $(( ($(date +%s%N) - t0) / 1000000 )) -lt $((D*1000)) ]; do
    snap; t=$(( ($(stat -c %.3Y /tmp/quest1-snap.ppm | tr -d .) - t0/1000000) ))
    echo "  ${t} ms $(lum)"
  done
  m=$(stat -c %.3Y $S | tr -d .); echo "  shown mark at $(( m - t0/1000000 )) ms"
done
on false; rm -f /tmp/quest1-snap.ppm
echo done
