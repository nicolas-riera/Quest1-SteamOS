#!/bin/sh
# stallbench.sh LIMIT_S [DRIVER.so]: a real Steam Link VR stream on the table for the stream stall test
# (docs/streaming.md, "Stalls with a lagging game"): Wi-Fi only (usb0 down: with the cable in, vrlink sends over both
# links), panels on at minimum brightness, optionally a test driver (one built with fake-stream-yaw.patch makes the
# head pose vrlink sends swing +-40 deg over 3 s). Everything is undone after LIMIT_S whatever happens: stream stopped,
# usb0 up, panels back to the proximity sensor. Log: /userdata/chromtest/bench.log. Run on the headset as root, with
# vrstream.sh and q1restart.sh in /root; close the PC's SteamVR before (a stale one gives no pictures). Test tool.
LIMIT=${1:-1500}
DRV=$2
LOG=/userdata/chromtest/bench.log
mkdir -p /userdata/chromtest
exec >> $LOG 2>&1
echo "== $(date +%T) stall bench start, limit $LIMIT s"
D=/opt/quest1-steamvr/quest1/bin/linuxarm64
if [ -n "$DRV" ]; then
	mkdir -p /userdata/chromtest/backup
	[ -e /userdata/chromtest/backup/driver_quest1.so.stallbench ] ||
		cp $D/driver_quest1.so /userdata/chromtest/backup/driver_quest1.so.stallbench
	cp "$DRV" $D/driver_quest1.so.new && mv $D/driver_quest1.so.new $D/driver_quest1.so
fi
M=/run/systemd/system/monado.service.d
mkdir -p $M
printf '[Service]\nEnvironment=QUEST1_IGNORE_PROX=1\n' > $M/zz-measure.conf
systemctl daemon-reload
# the panels at minimum brightness for as long as the drop-in exists (OLED burn-in)
( while [ -e $M/zz-measure.conf ]; do runuser -u steamos -- sh -c "echo 2 > /tmp/quest1-brightness"; sleep 2; done ) &
# the hard limit first, so that it holds whatever happens below
( sleep $LIMIT; echo "== $(date +%T) limit reached"
  rm -f /tmp/q1-fake-yaw
  sh /root/vrstream.sh stop; sleep 5
  for p in $(pgrep -x vrlinkrunthread); do kill $p; done
  ip link set usb0 up
  rm -f $M/zz-measure.conf; systemctl daemon-reload
  sh /root/q1restart.sh stallbench "bench end: panels back to the proximity sensor" \
	sh -c 'systemctl restart monado; sleep 3; quest1-frame restart'
  echo "== $(date +%T) bench stopped (a test driver stays installed: put the usual one back)" ) &
echo $! > /run/stallbench.limit
sh /root/q1restart.sh stallbench "stall bench: panels on" \
	sh -c 'systemctl restart monado; sleep 3; quest1-frame restart'
sleep 30
sh /root/q1restart.sh stallbench "stall bench: Steam for Steam Link VR" systemctl restart steam
sleep 25
ip link set usb0 down
echo "$(date +%T) usb0 down (Wi-Fi only)"
runuser -u steamos -- sh -c 'echo "40 3" > /tmp/q1-fake-yaw'
sh /root/vrstream.sh start
echo "$(date +%T) stream: $(pgrep -x vrlinkrunthread >/dev/null && echo up || echo down)"
