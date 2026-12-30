# Minimal logd stand-in: receives liblog datagrams on /dev/socket/logdw and prints them (journal).
# Installed as /usr/local/lib/holo/fakelogd.py (fakelogd.service).
#
# Also the Touch controllers' battery levels: trackingservice's IInputHub keeps 100 % (in Android
# Meta's Java services forward the level to it), but the sensors HAL logs them: its cache dump
# when a controller connects ("id : <16 hex>" ... "battery state : 60%") and each change
# ("Controller <8 hex>xxxxxxxx battery level changed: 50% -> 40%"). They go to
# /run/q1track/ctlbattery, "<first 8 hex of the device id> <percent>" per line, for q1trackd.
#
# And the paired controllers: the sensors HAL logs "Syncboss input <16 hex> hardware type N, subtype
# 1|2, revision <rev>" for each, the revision empty until the controller is connected; they go to
# /run/q1track/controllers, "<id> <1 left|2 right> <1 connected|0 not yet> <type: 2 Quest 1, 4 Quest 2>" per line, one
# controller a hand (another one that connects for it takes the place; a made-up one, below, beside it), for driver_quest1, q1-pairing and ovrstub's
# OVRRemoteService stand-in, without which trackingservice reports no controller. ovrstub announces a controller
# once it is connected: trackingservice ignores every announcement after a first one it could not act on.
#
# And the controllers that connect and do nothing because their firmware is older than Meta's library asks for (issue #267): "Controller
# <8 hex>xxxxxxxx firmware version mismatch.  Expected: 1.17.2, Actual: 1.14.2" each time one connects, and right after it "version mismatch
# ignored" for one that libq1jedi (src/q1track/q1lcon.h) gets the data of: such a one is not listed. libq1jedi says "mismatch" again if that data
# makes no sense. They go to /run/q1track/ctlfirmware, "<first 8 hex of the device id> <its version>" per line, for q1-pairing. Only Horizon
# OS updates them.
#
# The journal gets warnings and errors only, at most BURST lines per tag every 10 s (then a count of
# what was dropped): Meta's tracking logs ~300 lines/s (CONSTELLATION, VioInit...), which cost
# journald and this script CPU and pushed everything else out of the journal within minutes.
# FAKELOGD_LEVEL=V|D|I|W|E|F sets the lowest level printed (W by default).
#
# The tracking engine's map events (map context switches, map tracking gained/lost, relocalization; info lines, a
# few per minute at most) are always printed, and also appended to MAPLOG with the wall-clock time, which outlives
# the boot (the journal is volatile): what happened to the room's map when the headset was put on.
import os, re, socket, time

p = '/dev/socket/logdw'
os.makedirs('/dev/socket', exist_ok=True)
try: os.unlink(p)
except FileNotFoundError: pass
s = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM); s.bind(p); os.chmod(p, 0o666)
prio = 'VDIWEF'
min_pr = 2 + prio.index(os.environ.get('FAKELOGD_LEVEL', 'W')[:1].upper() or 'W')
BURST, WINDOW = 20, 10.0
window = {}  # tag -> [window start, lines printed, lines dropped]

# 2026-12-23, logs on for everybody: 29 700 lines in 6 h, the same few over and over (5700 "failed to extrapolate
# controller tracking state", 5400 "No tracked objects initialized"...). A line that only differs by its numbers is
# written once in REPEAT seconds; the next one says how many there were.
REPEAT, SEEN_MAX = 600.0, 1000
seen = {}  # (tag, message without its numbers) -> [last written, more since]
numbers_re = re.compile(r'0x[0-9a-fA-F]+|\d+')


def repeat(tag, msg, now):
    """None: this line is a repeat, leave it out. Else what to add to it."""
    key = (tag, numbers_re.sub('N', msg))
    e = seen.get(key)
    if e and now - e[0] < REPEAT:
        e[1] += 1
        return None
    more = ' (%d more like it in %.0f s)' % (e[1], now - e[0]) if e and e[1] else ''
    if len(seen) >= SEEN_MAX:
        seen.clear()
    seen[key] = [now, 0]
    return more


MAPLOG = '/var/log/quest1-map.log'  # shared with q1anchord
# 2026-12-01: 1 MB covered only ~6 hours: the engine's health monitor repeats "Map tracking did not run", "Performing big
# search" and "Perceptual HM" lines (each a throttled count) about once a second whenever map tracking struggles, ~65 %
# of the lines. Those three are now counted and written as one line a minute (SUMMARY), and the file is larger: the
# worn session where the room went wrong is still there when someone reads it. "Bad map tracking" lines stay one by one:
# q1anchord weighs them for its "bad" state.
MAPLOG_MAX = 4 * 1024 * 1024
SUMMARY = (('Map tracking did not run', 'map tracking did not run'), ('Performing big search', 'big searches'),
           ('Perceptual HM', '3DoF fallback delays'))
SUMMARY_EVERY = 60.0
summary = {}  # label -> occurrences (throttled counts included) since the last summary line
summary_at = time.monotonic()
throttled_re = re.compile(r'\[Throttled count=(\d+)\]')
# The engine's map life: contexts, map tracking, relocalization, saving (VegaMapSaver, "Submaps in Vio have changed"),
# why a map is not sent or built ("Rejecting map", "Skipping map building"), evictions, anchors. q1anchord reads
# these lines to tell driver_quest1 whether the room can be shown (docs/boundary.md).
map_re = re.compile(r'Map Context|map context|[Mm]ap tracking|promoted|demoted|[Rr]elocaliz|MapDB|placeAnchor|'
                    r'persistAnchor|loadMap|removeAllMaps|Anchor(Import|Export)|[Mm]ap ?[Ss]aver|Rejecting map|'
                    r'Skipping map building|Evicting|Submaps in Vio|[Pp]ose difference|Localization took|'
                    r'isRelocalizing|NoTracking|All submaps|Active map exists|no longer in the map|'
                    r'Cannot find .* anchor|Removing LRU|Saving current active map|Map valid|map building')
# Each of map_re's alternatives holds one of these (lower case): a line without any cannot match, and most lines are
# other news. map_re alone took 24 us a line on the headset (2026-12-04), these checks ~2.
MAP_KEYS = ('map', 'anchor', 'reloc', 'promoted', 'demoted', 'evicting', 'pose difference', 'localization',
            'notracking', 'lru')


def map_line(msg):
    low = msg.lower()
    return any(k in low for k in MAP_KEYS) and map_re.search(msg) is not None


def maplog(line):
    try:
        if os.path.getsize(MAPLOG) > MAPLOG_MAX:
            os.replace(MAPLOG, MAPLOG + '.1')
    except OSError:
        pass
    try:
        with open(MAPLOG, 'a') as f:
            f.write('%s %s\n' % (time.strftime('%Y-%m-%d %H:%M:%S'), line))
    except OSError:
        pass


BAT = '/run/q1track/ctlbattery'
cache_re = re.compile(r'id\s*:\s*([0-9a-f]{8})[0-9a-f]{8}\b.*?battery state\s*:\s*(\d+)%', re.S)
change_re = re.compile(r'Controller ([0-9a-f]{8})\w* battery level changed: \d+% -> (\d+)%')
dead_re = re.compile(r'\[[lr]con \(\s*\w+\) ([0-9a-f]{8})\w*\].*-> paired_dead_battery')
levels = {}

# The controllers' connection as the sensors HAL and trackingservice see it (a few lines per connection, info
# level): always printed, to follow a controller that never reaches SteamVR (2026-11-09).
ctl_re = re.compile(r'Syncboss input|stateChangeNotifierFunc|preparePairedControllerInfo|ControllerTrackingGlue|'
                    r'handleDevice(Connected|Disconnected)')

CTL = '/run/q1track/controllers'
input_re = re.compile(r'Syncboss input ([0-9a-f]{16}) hardware type (\d+), subtype ([12]), revision ?(\S*)')
ctls = {}  # id -> (subtype, connected, type)
connected_before = set()  # the ids seen connected
# The Touch controllers q1wmrhal makes up for the WMR ones (src/q1wmr/q1vtouch_model.h): listed for ovrstub, beside the hand's real
# ones, never in their place nor they in its; whoever shows controllers to the user leaves them out.
MADE_UP = '51574d52'


def write_atomic(path, lines):
    try:
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path + '.tmp', 'w') as f:
            f.writelines(lines)
        os.rename(path + '.tmp', path)
    except OSError:
        pass


def controller(msg):
    m = input_re.search(msg)
    if not m:
        return
    cid, kind, sub = m.group(1), int(m.group(2)), m.group(3)
    v = (sub, 1 if m.group(4) else 0, kind)
    if ctls.get(cid) != v:
        # a controller unpaired since (a Quest 1 one replaced by a Quest 2 one) is never logged again: a controller's
        # first connection for a hand takes its place. Only the first: two still paired for one hand then both stay
        # listed, instead of each line throwing the other out.
        if v[1] and cid not in connected_before:
            connected_before.add(cid)
            for k in [k for k, o in ctls.items() if k != cid and o[0] == sub and not (k.startswith(MADE_UP) or cid.startswith(MADE_UP))]:
                del ctls[k]
        ctls[cid] = v
        write_atomic(CTL, sorted('%s %s %d %d\n' % (k, s, c, t) for k, (s, c, t) in ctls.items()))


def battery(msg):
    m = cache_re.search(msg) or change_re.search(msg) or dead_re.search(msg)
    if not m:
        return
    pct = int(m.group(2)) if m.re is not dead_re else 0
    if levels.get(m.group(1)) == pct:
        return
    levels[m.group(1)] = pct
    write_atomic(BAT, ['%s %d\n' % kv for kv in levels.items()])


FIRMWARE = '/run/q1track/ctlfirmware'
firmware_re = re.compile(r'Controller ([0-9a-f]{8})\w* firmware version mismatch\.\s+Expected: ([\d.]+), Actual: ([\d.]+)')
ignored_re = re.compile(r'Controller ([0-9a-f]{8})\w* version mismatch ignored')  # (its data is taken all the same)
old_firmware = {}


def firmware(msg):
    m, ignored = firmware_re.search(msg), ignored_re.search(msg)
    if m:
        number = lambda v: [int(n) for n in v.split('.') if n]
        old = m.group(3) if number(m.group(3)) < number(m.group(2)) else None
    elif not ignored:
        return
    key, old = (m.group(1), old) if m else (ignored.group(1), None)
    if old_firmware.get(key) == old:
        return
    if old:
        old_firmware[key] = old
    else:
        del old_firmware[key]
    write_atomic(FIRMWARE, ['%s %s\n' % kv for kv in old_firmware.items()])


def handle(d):
    global summary_at
    # header: u8 log_id, u16 tid, u32 sec, u32 nsec (11 bytes), then u8 prio, tag\0, msg\0
    body = d[11:]
    if len(body) < 2: return
    pr = body[0]; rest = body[1:].split(b'\0')
    tag = rest[0].decode(errors='replace'); msg = rest[1].decode(errors='replace') if len(rest) > 1 else ''
    if tag.startswith('SyncBoss') and 'batter' in msg:
        battery(msg)
    if 'version mismatch' in msg:
        firmware(msg)
    if 'Syncboss input' in msg:
        controller(msg)
    if ctl_re.search(msg):
        print('%s/%s: %s' % (prio[pr - 2] if 2 <= pr <= 7 else '?', tag, msg.rstrip()), flush=True)
        return
    if summary and time.monotonic() - summary_at >= SUMMARY_EVERY:
        maplog('fakelogd: last %.0f s: %s' % (time.monotonic() - summary_at,
                                               ', '.join('%s %d' % kv for kv in sorted(summary.items()))))
        summary.clear()
        summary_at = time.monotonic()
    if map_line(msg) or any(k in msg for k, _ in SUMMARY):
        label = next((l for k, l in SUMMARY if k in msg), None)
        if label:
            m = throttled_re.search(msg)
            if not summary:
                summary_at = time.monotonic()
            summary[label] = summary.get(label, 0) + 1 + (int(m.group(1)) if m else 0)  # as q1anchord counts them
            return
        line = '%s/%s: %s' % (prio[pr - 2] if 2 <= pr <= 7 else '?', tag, msg.rstrip())
        print(line, flush=True)
        maplog(line)
        return
    if pr < min_pr:
        return
    now = time.monotonic()
    more = repeat(tag, msg, now)
    if more is None:
        return
    w = window.get(tag)
    if w is None or now - w[0] >= WINDOW:
        if w and w[2]:
            print('fakelogd: %d lines from %s dropped in %.0f s' % (w[2], tag, now - w[0]), flush=True)
        w = window[tag] = [now, 0, 0]
    if w[1] >= BURST:
        w[2] += 1
        return
    w[1] += 1
    print('%s/%s: %s%s' % (prio[pr - 2] if 2 <= pr <= 7 else '?', tag, msg.rstrip(), more), flush=True)


# Read in batches, at most 5 times a second (2026-12-04, measured with /proc/<pid>/schedstat): woken for each of the
# ~180 lines a second (the controllers' tracking errors while they are off are most of them), the loop took 4.8 % of a
# core for ~9 us of work a line (a cold core at a low clock each time); in batches 20 times a second 2.3 %, 5 times
# 1.6 %. The lines reach the journal up to 0.2 s later. The socket's queue holds far more than 0.2 s of lines
# (net.unix.max_dgram_qlen 512).
while True:
    batch = [s.recv(65536)]
    try:
        while True:
            batch.append(s.recv(65536, socket.MSG_DONTWAIT))
    except BlockingIOError:
        pass
    for d in batch:
        handle(d)
    time.sleep(0.2)
