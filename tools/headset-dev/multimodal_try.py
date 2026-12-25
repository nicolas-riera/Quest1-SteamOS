#!/usr/bin/env python3
"""The first try of a camera mode with controllers and hands together (issue #177, docs/hand-tracking.md "The first try").

On the headset, as root, SteamOS in Meta tracking mode, the headset WORN by someone who has both Touch controllers:

    timeout 30  python3 multimodal_try.py check      reads only: what the try needs is there
    timeout 900 python3 multimodal_try.py run        about 8 min; says what to do before each step
    timeout 120 python3 multimodal_try.py undo       if `run` was cut (a timer does it after 15 min anyway)

`run` binds a camera mux configuration of ours over Meta's, in cameramuxmodeservice's namespace only, by a drop-in in
/run (a reboot removes it): Meta's `default` mode unchanged, and in place of the two hands modes, `default` with the
hand engine given the HEADSET frames. It restarts Meta's tracking twice through /root/q1restart.sh. No Meta partition
is written and no Meta file is kept: the configuration is made from the headset's own at run time, in /run.
"""
import json
import os
import re
import signal
import struct
import subprocess
import sys
import time

CONFIG = "/system/etc/cameramuxmode/config.json"
MUX = "/run/q1track/mux-multimodal.json"
DROPIN = "/run/systemd/system/android-cameramuxmode.service.d/zz-multimodal.conf"
STATE = "/run/q1track/multimodal-state"
SETTING = "/tmp/quest1-hands"
POSES = "/run/q1track/poses"
RINGS = {"headset": "/dev/shm/quest1-cameras", "controller": "/dev/shm/quest1-ctlcams"}
DEADMAN = "q1-multimodal-undo"
HAND_PREF = "hand_tracking_enabled"
MULTI_PREF = "multimodal_hands_and_controllers_enabled"
ENV = ["ANDROID_ROOT=/system", "ANDROID_DATA=/data", "ANDROID_RUNTIME_ROOT=/apex/com.android.runtime"]

POS_TRACKED = 0x2  # q1track_shm.h
POSE_AT = {"head": 40, "left": 144 + 40, "right": 288 + 40}
CONNECTED_AT = {"left": 144 + 8, "right": 288 + 8}
SHM_BYTES = 432


def multimodal_config(modes):
    """Meta's mux modes with the two hands modes replaced by: the default mode, the hand engine on the HEADSET frames."""
    base = modes["default"]
    if base["frameConfiguration"] != ["HEADSET", "CONTROLLER"]:
        raise ValueError("the default mode is not HEADSET + CONTROLLER: %r" % base["frameConfiguration"])
    both = json.loads(json.dumps(base))
    both["consumerToFrameTypesMap"]["HandTrackingEngine"] = ["HEADSET"]
    out = dict(modes)
    for name in ("HandTracking", "HandTrackingUseIOT"):
        if name not in modes:
            raise ValueError("no mode %s" % name)
        out[name] = both
    return out


def read_poses(data):
    """One copy of q1track_shm (its first SHM_BYTES): {who: (valid, status, sample_ns)}, {side: connected}."""
    if struct.unpack_from("<I", data, 0)[0] != 0x4B525431:
        raise ValueError("not q1track's shared memory")
    poses = {who: struct.unpack_from("<IIq", data, at) for who, at in POSE_AT.items()}
    connected = {who: struct.unpack_from("<I", data, at)[0] for who, at in CONNECTED_AT.items()}
    return poses, connected


HANDS_LINE = re.compile(r"mode \d+ enabled (\d+) .*\| L tracked \d+ status \d+ age -?\d+ ms ([\d.]+)/s"
                        r" \| R tracked \d+ status \d+ age -?\d+ ms ([\d.]+)/s")
HEAD_LINE = re.compile(r"(\d+)/(\d+) head samples valid, status ([0-9a-f]+)")


def hands_rates(log):
    """q1handsd's lines while the system tracks hands: (mean left, mean right) new tracked samples a second, lines."""
    rows = [(float(l), float(r)) for on, l, r in HANDS_LINE.findall(log) if on == "1"]
    if not rows:
        return 0.0, 0.0, 0
    return sum(l for l, _ in rows) / len(rows), sum(r for _, r in rows) / len(rows), len(rows)


def head_valid(log):
    """q1trackd's lines: (valid, samples) summed, and the statuses seen."""
    rows = HEAD_LINE.findall(log)
    return sum(int(v) for v, _, _ in rows), sum(int(n) for _, n, _ in rows), sorted({s for _, _, s in rows})


def ring_count(data):
    """write_count of a camera ring's header (quest1_camera_ring.h)."""
    if len(data) < 28 or struct.unpack_from("<I", data, 0)[0] != 0x52433151:
        return None
    return struct.unpack_from("<I", data, 24)[0]


# --- the headset ---

def sh(*cmd, timeout=90):
    return subprocess.run(list(cmd), capture_output=True, text=True, timeout=timeout)


def android(*cmd):
    """A bionic program in the tracking stack's property area (as `holo-android-tracking cli` does)."""
    r = sh("unshare", "-m", "sh", "-c",
           'mount --bind /run/q1track/__properties__ /dev/__properties__ && exec "$@"', "sh", "env", *ENV, *cmd,
           timeout=20)
    return (r.stdout + r.stderr).strip()


def pref(key, on):
    out = android("/system/bin/oculuspreferences", "--setc", key, "true" if on else "false")
    print("  %s -> %s: %s" % (key, on, out.splitlines()[-1] if out else "(no answer)"))


def write_setting(text):
    """As steamos: /tmp is sticky and protected_regular."""
    sh("runuser", "-u", "steamos", "--", "sh", "-c", 'printf "%s\\n" "$1" > ' + SETTING, "sh", text)


def restart_stack():
    r = sh("sh", "/root/q1restart.sh", os.environ.get("WHO", "main"), "multimodal try",
           "/usr/local/sbin/holo-android-tracking", "restart", timeout=300)
    if r.returncode:
        raise RuntimeError("the tracking did not restart: " + r.stderr.strip())


def journal(unit, since):
    return sh("journalctl", "-u", unit, "--since", "@%d" % since, "-o", "cat", "--no-pager").stdout


def ticks(pid):
    out = {}
    try:
        for t in os.listdir("/proc/%s/task" % pid):
            with open("/proc/%s/task/%s/stat" % (pid, t)) as f:
                name, rest = f.read().split("(", 1)[1].rsplit(")", 1)
            v = rest.split()
            out[t] = (name, int(v[11]) + int(v[12]))
    except OSError:
        pass
    return out


def busy():
    with open("/proc/stat") as f:
        v = [int(x) for x in f.readline().split()[1:9]]
    return sum(v) - v[3] - v[4], sum(v)


def ring(path):
    try:
        with open(path, "rb") as f:
            return ring_count(f.read(28))
    except OSError:
        return None


def measure(label, seconds):
    pids = {u: sh("systemctl", "show", "-p", "MainPID", "--value", u).stdout.strip()
            for u in ("android-trackingservice", "android-q1handsd")}
    since = int(time.time()) + 1
    time.sleep(1.5)

    def touch():
        for p in RINGS.values():
            with open(p + ".times", "a"):
                os.utime(p + ".times")

    touch()
    time.sleep(1)  # camtap looks at the .times file twice a second
    count0 = {k: ring(p) for k, p in RINGS.items()}
    t0, cpu0, busy0 = time.monotonic(), {u: ticks(p) for u, p in pids.items()}, busy()
    seen = {w: [0, 0] for w in POSE_AT}  # position tracked, connected
    n = touched = 0
    while time.monotonic() - t0 < seconds:
        if time.monotonic() - touched > 1:
            touch()
            touched = time.monotonic()
        with open(POSES, "rb") as f:
            data = f.read(SHM_BYTES)
        with open(POSES, "rb") as f:
            again = struct.unpack_from("<I", f.read(12), 8)[0]
        if struct.unpack_from("<I", data, 8)[0] == again and not again & 1:  # the seqlock
            poses, connected = read_poses(data)
            n += 1
            for who, (valid, status, _) in poses.items():
                on = who == "head" or connected[who]
                seen[who][0] += bool(on and valid and status & POS_TRACKED)
                seen[who][1] += bool(on)
        time.sleep(0.02)
    t = time.monotonic() - t0
    count1 = {k: ring(p) for k, p in RINGS.items()}
    cpu1, busy1 = {u: ticks(p) for u, p in pids.items()}, busy()
    hz = os.sysconf("SC_CLK_TCK")
    print("\n== %s (%.0f s)" % (label, t))
    for k in RINGS:
        if count0[k] is None or count1[k] is None:
            print("  %s frames: no ring (camtap not loaded, or none yet)" % k)
        else:
            print("  %s frames: %.1f a second" % (k, (count1[k] - count0[k]) / t))
    for who, (tracked, connected) in seen.items():
        print("  %-5s position tracked %3.0f %%, connected %3.0f %%" %
              (who, 100.0 * tracked / max(n, 1), 100.0 * connected / max(n, 1)))
    v, total, status = head_valid(journal("android-q1trackd", since))
    print("  q1trackd: %d/%d head samples valid, status %s" % (v, total, ",".join(status)))
    left, right, lines = hands_rates(journal("android-q1handsd", since))
    print("  hands found: left %.1f/s, right %.1f/s (%d q1handsd lines in hands mode)" % (left, right, lines))
    engine = [l for l in journal("android-trackingservice", since).splitlines() if "q1engines" in l]
    for l in engine[-4:]:
        print("  " + l)
    for u in pids:
        rows = sorted(((100.0 * (c - cpu0[u].get(tid, (name, 0))[1]) / hz / t, name)
                       for tid, (name, c) in cpu1[u].items()), reverse=True)
        print("  CPU %s: %.0f %% of a core; %s" %
              (u, sum(r[0] for r in rows), ", ".join("%s %.0f" % (name, c) for c, name in rows[:6] if c >= 1)))
    print("  all cores: %.0f %% busy" % (100.0 * (busy1[0] - busy0[0]) / max(1, busy1[1] - busy0[1])))
    mux = android("/system/bin/dumpsys", "cameramuxmodeservice")
    print("\n".join("  mux: " + l for l in mux.splitlines()[:40]))
    sys.stdout.flush()


def step(text, seconds=20):
    print("\n>>> %s  (starts in %d s)" % (text, seconds), flush=True)
    time.sleep(seconds)


def check():
    bad = []
    for p in (CONFIG, POSES, "/root/q1restart.sh", "/system/bin/oculuspreferences"):
        if not os.path.exists(p):
            bad.append("missing " + p)
    if os.path.exists("/tmp/quest1-unworn"):
        bad.append("the headset is not worn: the cameras are off")
    for u in ("android-trackingservice", "android-q1handsd", "android-q1trackd", "android-cameramuxmode"):
        if sh("systemctl", "is-active", "-q", u).returncode:
            bad.append(u + " is not running")
    try:
        with open("/etc/quest1-hands") as f:
            if f.read().startswith(("auto", "hands")):
                bad.append("/etc/quest1-hands overrides the setting: remove it for the try")
    except OSError:
        pass
    if not bad:
        try:
            with open(CONFIG) as f:
                multimodal_config(json.load(f))
        except (KeyError, ValueError) as e:
            bad.append("another mux configuration than the one read: %s" % e)
    print("\n".join(bad) if bad else "ready")
    print("v72 hands: %s" % os.path.exists("/etc/systemd/system/android-trackingservice.service.d/hands-v72.conf"))
    print("camtap rings: %s" % {k: ring(p) is not None for k, p in RINGS.items()})
    return not bad


def undo():
    if not os.path.exists(STATE):
        print("nothing to undo")
        return
    with open(STATE) as f:
        setting = f.read().strip()
    pref(HAND_PREF, False)
    pref(MULTI_PREF, False)  # its default; nothing of ours sets it
    if os.path.exists(DROPIN):
        os.remove(DROPIN)
        sh("systemctl", "daemon-reload")
        restart_stack()
    if os.path.exists(MUX):
        os.remove(MUX)
    write_setting(setting or "off")
    os.remove(STATE)
    print("undone: Meta's configuration, preferences off, %s = %s" % (SETTING, setting or "off"))


def run():
    if not check():
        return 1
    if os.path.exists(STATE):
        print("a try is in place: run `undo` first")
        return 1
    try:
        with open(SETTING) as f:
            before = f.read().strip()
    except OSError:
        before = ""
    with open(STATE, "w") as f:
        f.write(before)
    for s in (signal.SIGTERM, signal.SIGHUP, signal.SIGINT):
        signal.signal(s, lambda *_: sys.exit("cut"))
    sh("systemd-run", "-q", "--collect", "--unit=" + DEADMAN, "--on-active=900",
       sys.executable, os.path.abspath(__file__), "undo")
    try:
        write_setting("off")  # q1handsd then leaves the preferences to us
        time.sleep(2)
        step("1/5 today's controllers. One controller in each hand, move them and look around")
        measure("1 default mode, Meta's configuration", 60)
        step("2/5 today's hands. Put BOTH controllers down, out of the way; both hands open in front of you")
        pref(HAND_PREF, True)
        time.sleep(5)
        measure("2 HandTracking, Meta's configuration (HEADSET + HAND)", 60)
        pref(HAND_PREF, False)

        os.makedirs(os.path.dirname(DROPIN), exist_ok=True)
        with open(CONFIG) as f:
            made = multimodal_config(json.load(f))
        with open(MUX, "w") as f:
            json.dump(made, f)
        os.chmod(MUX, 0o644)
        with open(DROPIN, "w") as f:
            f.write("[Service]\nBindReadOnlyPaths=%s:%s\n" % (MUX, CONFIG))
        sh("systemctl", "daemon-reload")
        print("\nour configuration bound, the tracking restarts (~30 s): stand still", flush=True)
        restart_stack()
        time.sleep(20)
        step("3/5 ours, hands not asked for. Press a button on each controller, then hold both and look around")
        measure("3 default mode, our file bound (must equal 1)", 60)
        step("4/5 BOTH AT ONCE. Keep the RIGHT controller in your right hand and move it; put the left one down and "
             "keep your LEFT hand open in front of you")
        pref(MULTI_PREF, True)
        pref(HAND_PREF, True)
        time.sleep(5)
        measure("4 multimodal (HEADSET + CONTROLLER, hands on HEADSET)", 90)
        step("5/5 put both controllers down where you can see them; both hands in view, not touching them")
        measure("5 multimodal, controllers lying (must stay connected)", 60)
    finally:
        undo()
        sh("systemctl", "stop", DEADMAN + ".timer")
        for u in ("android-trackingservice", "android-q1handsd"):
            print("%s: %s" % (u, sh("systemctl", "is-active", u).stdout.strip()))
    step("after: take both controllers again", 10)
    measure("6 after the undo (must equal 1)", 30)
    return 0


def main(argv):
    command = argv[0] if argv else ""
    if command == "check":
        return 0 if check() else 1
    if command == "run":
        return run()
    if command == "undo":
        undo()
        return 0
    print(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
