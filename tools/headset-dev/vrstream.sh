#!/bin/sh
# vrstream.sh start|stop (as root on the headset, cdp2.py next to it): Steam Link VR from the headset, without the user.
# start waits for Steam's web UI (up to 10 min: SharedJSContext comes ~4 min after a Steam start), then asks for the
# stream to the PC last streamed from (its id read from Steam's log, never printed) until vrlink runs (3 min).
C="python3 $(dirname "$0")/cdp2.py SharedJSContext"
L=/home/steamos/.local/share/Steam/logs/remote_connections.txt
js() { $C "[[\"Runtime.evaluate\", {\"expression\": \"$1\", \"returnByValue\": true}]]" 2>/dev/null; }
running() { pgrep -x vrlinkrunthread >/dev/null; }
case "$1" in
start)
	# Steam rotates the log at its start: the last stream can be in the previous one
	id=$(grep -a -h -o "starting appid 250820 on [0-9]*" "${L%.txt}.previous.txt" $L 2>/dev/null | tail -1 | awk '{print $NF}')
	[ -n "$id" ] || { echo "vrstream: no PC in Steam's log (stream once from the PC's side)"; exit 1; }
	i=0; until js "typeof SteamClient.Apps.StreamGame" | grep -q function; do
		i=$((i + 1)); [ $i -gt 300 ] && { echo "vrstream: Steam's UI not ready"; exit 1; }; sleep 2
	done
	# asked again after 14 s: right after a wake Steam has lost the PC and drops the first ask ("StartStream failed: not authenticated"),
	# and has it back 2 to 7 s later. One a minute, as until 2026-12-25, made 67 s of it; a start that works is seen within 5 s
	for try in 1 2 3 4 5 6 7 8 9 10 11 12 13; do
		running && break
		js "SteamClient.Apps.StreamGame(250820, '$id', -1)" >/dev/null
		j=0; while [ $j -lt 7 ] && ! running; do sleep 2; j=$((j + 1)); done
	done
	running && echo "vrstream: vrlink runs" || { echo "vrstream: vrlink did not start"; exit 1; } ;;
stop)
	# Steam's client has no call that ends a session here (StopStreamingSession is the host's own and wants its ID);
	# vrlink ended by SIGTERM leaves cleanly and Steam can start a new session at once (docs/streaming.md)
	p=$(pgrep -x vrlinkrunthread) || exit 0
	kill -TERM $p
	i=0; while kill -0 $p 2>/dev/null && [ $i -lt 20 ]; do sleep 0.5; i=$((i + 1)); done
	if kill -0 $p 2>/dev/null; then echo "vrstream: vrlink still there"; exit 1; fi ;;
*) echo "usage: $0 start|stop"; exit 2 ;;
esac
