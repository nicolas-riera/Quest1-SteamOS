#!/bin/sh
# spectbench.sh LABEL [SECONDS]: the stream's heavy cases with a controller in each hand, as worn (root, on the headset;
# a stream running, the panels on: AGENTS.md section 6). Six states: the stream alone, the dashboard, each with and
# without the room view, then the dashboard opened and closed with the room view on. For each: vrcompositor's fps,
# Monado's warp, its late commits, GPU time per context (gputrace.sh, gpuexcl.py, dashcycle.py and vrmailbox.py in /root).
# Without simulated controllers the same bench gave 71 fps where the worn session fell to 25-55 (2026-12-16): the
# controllers' models, the pointer and Meta's hands are drawn whenever the dashboard is open.
L=$1; S=${2:-12}; LOG=/tmp/quest1-compat-vrcompositor.log
press() { runuser -u steamos -- sh -c "printf '$1' > /tmp/quest1-ctrl-press"; sleep 1; }
hands() { press 'left connected 60\nright connected 60\n'; }
room() { for t in set_camera_roomview_enabled set_camera_roomview_enabled_forsceneapps; do
	python3 /root/vrmailbox.py vrcompositor_systemlayer "{\"type\":\"$t\",\"enabled\":$1}" 0.3 >/dev/null; done; }
dash() { python3 - "$1" <<'P'
import sys
want = sys.argv[1]
sys.argv = [sys.argv[0], '0', '/dev/null']
exec(open('/root/dashcycle.py').read().replace('\nmain()\n', '\n'))
if (vrdash(want) == 'visible') != (want == 'show'):
    print('!! the dashboard is not as asked:', want)
P
hands; }
m() {
	J=$(date '+%Y-%m-%d %H:%M:%S'); N=$(wc -l < $LOG)
	[ -n "$2" ] && for i in 1 2 3; do sleep 3; press 'left system 1 0.2\n'; hands; done
	sleep $((S / 2)); sh /root/gputrace.sh 1 >/dev/null 2>&1; python3 /root/gpuexcl.py > /tmp/q1-gpu.txt 2>&1; sleep $((S / 2))
	python3 - "$L $1" "$J" "$N" <<'P'
import re, statistics as st, subprocess, sys
label, since, n = sys.argv[1:]
log = ''.join(open('/tmp/quest1-compat-vrcompositor.log', errors='replace').readlines()[int(n):])
fps = [float(x) for x in re.findall(r'display: ([\d.]+) fps', log)] or [0]
j = subprocess.run(['journalctl', '-u', 'monado', '--since', since, '--no-pager', '-o', 'cat'], stdout=subprocess.PIPE,
                   text=True, errors='replace').stdout
w = [tuple(map(float, x)) for x in re.findall(r'direct: ([\d.]+)/s warped .*?gpu ([\d.]+) ms avg \(max ([\d.]+)\).*?late (\d+)', j)]
s = re.findall(r'spectator: ([\d.]+) frames/s, gpu ([\d.]+) ms', j)
g = open('/tmp/q1-gpu.txt').read()
excl = lambda name: (re.findall(name + r'.*?excl\s+([\d.]+)', g) or ['?'])[0]
busy = (re.findall(r'busy (\d+)%', g) or ['?'])[0]
print('%-22s fps %.1f (min %.1f) | warp %.2f ms (max %.1f) late %d | spectator %s | GPU %s %%: vrcompositor %s, Monado %s ms/vsync' % (
    label, st.mean(fps), min(fps), st.mean([x[1] for x in w] or [0]), max([x[2] for x in w] or [0]), sum(x[3] for x in w),
    '%s/s %s ms' % s[-1] if s else 'off', busy, excl('q1compat'), excl('vsync')))
P
}
hands
room false; dash hide; sleep 4; m stream
dash show; sleep 4; m dashboard
room true; sleep 4; hands; m dashboard+room
dash hide; sleep 4; m room
m 'room+toggling' 1
room false; dash hide
