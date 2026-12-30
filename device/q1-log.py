#!/usr/bin/env python3
"""quest1-log: one switch for our logs (issue #116, docs/rootfs-build.md "Logs").

on (with no setting; the normal install sets off): our services write to the journal (volatile: in RAM, 64 MB at most, device/native-setup.sh), the
Vulkan layer to /tmp/quest1-compat-<program>.log (1 MB, then one older copy: src/vklayer-steamvr/quest1_logcap.h).

off: our services' output no longer reaches the journal (a LogLevelMax=notice drop-in each: lines below notice go,
which is all of a plain stdout or stderr line), and the layer logs nothing. A drop-in takes effect when its service
starts again (the next boot); the layer reads the setting when a program starts. What writes to the kernel's log looks
at the setting itself (q1-memguard, q1-led, q1-core) or is not started (q1-hangwatch). No core dump is written either
(q1-core, device/holo-perf.sh: a process's memory), nor the ADSP crash log (/var/log/quest1-adsp.log, holo-audio.sh), nor
a stream's stall records (src/v4l2shim/quest1_vrlink.c), nor Encore's log (~/.local/share/encore; the engine's own, which says why a
game stopped, is deleted as the game ends).

Not switched, because something reads it to work: android-ovrstub's output (holo-android-tracking.sh waits for its
"client registered"), the map events fakelogd copies to /var/log/quest1-map.log for q1anchord (written to the file,
not through the journal; 4 MB and one older copy), the sleep log (/userdata/quest1-sleep.log, ~64 kB at most).

Who sets it: the install (installer/update.py fresh --logs: on unless asked off), this
command, and SteamVR's "Oculus Quest" page ("Logs"): the driver shows the setting there and writes a change to
/tmp/quest1-logs, which q1-log.path (device/holo-logs.sh) hands to `quest1-log follow`.

Usage: quest1-log on|off    set it
       quest1-log status    print it, and the services it switches
       quest1-log report [FOLDER|-]
                            one archive of logs without personal data, to send for help (in /tmp, or on the output)
       quest1-log apply     write the drop-ins the setting asks for (the install runs it; no setting yet: on)
       quest1-log follow    take the page's choice from /tmp/quest1-logs (q1-log.service)
"""
import glob
import io
import json
import os
import re
import socket
import stat
import subprocess
import sys
import tarfile
import tempfile
import time

CONF = "/etc/quest1/log.conf"
FROM_PAGE = "/tmp/quest1-logs"  # written by the SteamVR driver (user steamos): "on" or "off"
UNITS_DIR = "/etc/systemd/system"
DROPIN = "zz-quest1-log.conf"
DROPIN_TEXT = "# quest1-log off (device/q1-log.py, issue #116)\n[Service]\nLogLevelMax=notice\n"
# A service that does nothing but log, past the journal (/dev/kmsg): not started while the logs are off
ONLY_LOGS = ("q1-hangwatch.service",)
NOT_STARTED = "# quest1-log off (device/q1-log.py): it only logs\n[Unit]\nConditionPathExists=!/\n"

# Every service we install or override: its output goes to the journal, so it follows the switch. A new one goes here or
# in EXEMPT, or tests/test_log_switch.py fails. 2026-12-23: the list was the 15 loudest of one boot, and 60 others wrote
# on with the logs off, android-sensors-hal among them, by then the loudest of all (39 300 lines in 6 hours; fakelogd
# 29 700, monado 20 300).
UNITS = tuple(name + ".service" for name in """
    android-adsprpcd android-ashmemd android-calibration android-cameramuxmode android-configstore android-gralloc
    android-hwservicemanager android-iad android-modem android-modem-prep android-modem-rpc android-modem-wifi
    android-power-hal android-q1anchord android-q1anchord-restore android-q1hands-prep android-q1handsd android-q1trackd
    android-runtimeipcbroker android-sensors-hal android-settingsserver android-telemetry-hal android-tracking-boot
    android-tracking-setup android-trackingservice android-vrfocus
    fakelogd holo-android-blobs holo-audio monado steam steam-screen systemd-suspend xvfb
    q1-cpuset q1-cpuset-quick q1-dumps-trim q1-handviz q1-hangwatch q1-log q1-mains q1-memguard
    q1-oobe-done q1-pairing q1-perfhud q1-ptprovider q1-qam q1-shmclean q1-steamos-manager q1-steamui-patch q1-trim
    q1-wifikeys q1-wifipower q1-wifiwatch q1-wmr
    quest1-aecgate quest1-apps quest1-battery quest1-bluetooth quest1-bootlogo quest1-bootsplash quest1-carry
    quest1-charge-poweroff quest1-chargesound quest1-complete quest1-cpufreq quest1-encore quest1-encore-engine quest1-fan-bye quest1-frame-dashboard quest1-io quest1-jack
    quest1-led quest1-led-bye quest1-linux-x86
    quest1-pair quest1-powerbutton quest1-prefetch quest1-radios quest1-share quest1-steam-page quest1-steamvr quest1-swapfile quest1-update
    quest1-update-confirm quest1-usb-shell
    quest1-video-nodes quest1-volkeys quest1-vrsession quest1-zram
    q1-hands-repair quest1-sleep-wake-
""".split())  # the last line: started by systemd-run; a name that ends with "-" stands for all that begin so (systemd.unit(5))
EXEMPT = (
    "android-ovrstub.service",  # holo-android-tracking.sh waits for its "client registered" line
    "q1screencast.service",     # the session's unit (user journal), a few lines
)


def read_state():
    """"off" only for a "log=off" line, as the layer reads it (quest1_logcap.h); no file or anything else: "on"."""
    on = True
    try:
        with open(CONF) as f:
            for line in f:
                key, sep, value = line.strip().partition("=")
                if sep and key.strip() == "log":
                    words = value.split()
                    on = not (words and words[0] == "off")
    except OSError:
        pass
    return "on" if on else "off"


def write_state(state):
    os.makedirs(os.path.dirname(CONF), exist_ok=True)
    tmp = CONF + ".new"
    with open(tmp, "w") as f:
        f.write(f"# quest1-log on|off: our logs (device/q1-log.py, issue #116)\nlog={state}\n")
    os.replace(tmp, CONF)


def apply(state):
    """The drop-ins for state; True if one was written or removed."""
    changed = False
    for unit in UNITS:
        text = NOT_STARTED if unit in ONLY_LOGS else DROPIN_TEXT
        d = os.path.join(UNITS_DIR, unit + ".d")
        path = os.path.join(d, DROPIN)
        if state == "off":
            try:
                with open(path) as f:
                    same = f.read() == text
            except OSError:
                same = False
            if not same:
                os.makedirs(d, exist_ok=True)
                with open(path, "w") as f:
                    f.write(text)
                changed = True
        elif os.path.exists(path):
            os.remove(path)
            try:
                os.rmdir(d)  # only if nothing else is in it
            except OSError:
                pass
            changed = True
    if changed and os.path.isdir("/run/systemd/system"):  # a running system, not the image build's chroot
        subprocess.run(["systemctl", "daemon-reload"], check=False)
    return changed


def switched():
    return [u for u in UNITS if os.path.exists(os.path.join(UNITS_DIR, u + ".d", DROPIN))]


# ---- quest1-log report: one scrubbed archive to send for help (2026-12-23, docs/rootfs-build.md "Logs") ----
#
# Only the sources named here are read: never a core or a minidump, Steam's log folder, vrlink's log, a configuration
# file, a snapshot or a recording. Each part may fail alone (a half broken headset), each has a size limit and all
# together one, and the whole run has a deadline. Everything goes through Scrubber: the values this headset knows
# (names, addresses, serial) replaced literally, then patterns, then whole lines dropped.

ROOT = ""  # a test's made-up root
REPORT_MAX = 8 * 1024 * 1024  # of text, before compression
DEADLINE, COMMAND_TIMEOUT = 90.0, 30.0
JOURNAL_LINES = 60000
# Units whose lines say who and where (addresses, network and host names), or are no part of the headset's software
DROP_UNITS = ("sshd", "NetworkManager", "wpa_supplicant", "systemd-networkd", "systemd-resolved", "systemd-timesyncd",
              "q1-wifikeys", "user@", "session-", "avahi", "bluetooth.service")
# Steam's own output can name the account, the PC and its connections: only our lines and failures are kept
FEW_UNITS = ("steam.service", "steam-screen.service")
FEW_KEEP = re.compile(r"quest1|\bq1[a-z_]*\b|\b(error|fail|crash|assert|abort|segfault|signal)", re.I)
# Dropped whole: what may hold vrlink's connection id or a secret, and the head's and hands' motion
DROP_LINE = re.compile(
    r"connection.?id|session.?id|driver_vrlink|remote ?client|password|passwd|\bpsk\b|\btoken\b|authorization"
    r"|q1handsd: (raw |hand [LR] |[LR] bends)", re.I)
MOTION = re.compile(r"\b(pos|rot) (\[[^\]]*\]|(-?\d+\.\d+ ){2,}-?\d+\.\d+)")
PATTERNS = (
    (re.compile(r"\b[\w.+-]+@[\w-]+\.[\w.-]+\b(?<!\.service)(?<!\.socket)"), "<email>"),
    (re.compile(r"(?<![0-9A-Fa-f])(?:[0-9A-Fa-f]{2}[:_-]){5}[0-9A-Fa-f]{2}(?![0-9A-Fa-f])"), "<mac>"),
    (re.compile(r"(?<![\d.])(?!127\.|0\.0\.0\.0|255\.)(?:\d{1,3}\.){3}\d{1,3}(?![\d.])"), "<ip>"),
    (re.compile(r"(?<![\w:])(?:(?:[0-9A-Fa-f]{1,4}:){4,7}[0-9A-Fa-f]{1,4}"
                r"|(?:[0-9A-Fa-f]{1,4}:)+:(?:[0-9A-Fa-f]{1,4}(?::[0-9A-Fa-f]{1,4})*)?)(?![\w:])"), "<ip6>"),
    (re.compile(r"7656119\d{10}"), "<steamid>"),
    (re.compile(r"\[U:1:\d+\]|STEAM_\d:\d:\d+"), "<steamid>"),
    (re.compile(r"\b[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}\b", re.I), "<uuid>"),
    (re.compile(r"(?<![\w])(?!ffffff)(?:[0-9a-fA-F]{32,}|[0-9a-f]{16})(?![\w])"), "<hex>"),
    (re.compile(r"\b(?=[0-9A-Z]{0,13}\d)(?=[0-9A-Z]{0,13}[A-Z])[0-9A-Z]{14}\b"), "<serial>"),
    (re.compile(r"(?<![\w+=])(?!_Z)(?=[\w+=]*\d)(?=[\w+=]*[a-z])(?=[\w+=]*[A-Z])[A-Za-z0-9+=]{32,}(?![\w+=])"), "<token>"),
    (re.compile(r"(?i)\b(ssid|hostname|account(?:name)?|persona(?:name)?|username|serial(?:no| number|_number)?)"
                r"(\s*[=:]\s*|\s+(?=['\"]))(\"[^\"]*\"|'[^']*'|[^\s,;]+)"), r"\1\2<hidden>"),
    (re.compile(r"/home/(?!steamos\b)[^/\s]+"), "/home/<user>"),
)
# Values too common to replace wherever they are
PLAIN = {"steam", "steamos", "steamvr", "root", "localhost", "oculus", "quest", "monterey", "linux", "user", "wlan",
         "deck", "steamdeck", "holo", "arm64", "true", "false", "none", "unknown", "oculus-quest", "quest1"}


def read_tail(path, limit, follow=False):
    """The last `limit` bytes of a plain file, or "". Not through a link: steamos writes in /tmp, root reads."""
    full = ROOT + path
    if not follow and os.path.realpath(full) != os.path.join(os.path.realpath(os.path.dirname(full)),
                                                            os.path.basename(full)):
        return ""
    fd = os.open(full, os.O_RDONLY | getattr(os, "O_NONBLOCK", 0))
    try:
        st = os.fstat(fd)
        if not stat.S_ISREG(st.st_mode):
            return ""
        if st.st_size > limit:
            os.lseek(fd, st.st_size - limit, os.SEEK_SET)
        chunks, left = [], limit
        while left > 0:
            block = os.read(fd, min(left, 1 << 20))
            if not block:
                break
            chunks.append(block)
            left -= len(block)
    finally:
        os.close(fd)
    text = b"".join(chunks).decode("utf-8", "replace")
    if st.st_size > limit:
        text = "[cut: the last %d bytes of %d]\n" % (limit, st.st_size) + text.partition("\n")[2]
    return text


def run_command(cmd, timeout):
    """The command's output (to a file, so that a huge one stays off the memory), its last 16 MB."""
    with tempfile.TemporaryFile() as out:
        try:
            subprocess.run(cmd, stdout=out, stderr=subprocess.STDOUT, timeout=timeout, check=False)
        except subprocess.TimeoutExpired:
            out.write(b"\n[timed out]\n")
        size = out.seek(0, os.SEEK_END)
        out.seek(max(0, size - (16 << 20)))
        return out.read().decode("utf-8", "replace")


def find(pattern):
    return sorted(p[len(ROOT):].replace(os.sep, "/") for p in glob.glob(ROOT + pattern))


def known_values():
    """What this headset knows that says who or where: read only to be taken out. {value: its label}."""
    found = {}

    def add(label, value):
        value = value.strip().strip('"\0')
        if len(value) >= 3 and value.lower() not in PLAIN and not value.isdigit() or len(value) >= 8:
            found.setdefault(value, label)

    def read(path):
        try:
            return read_tail(path, 1 << 20, follow=True)  # system files, some of them links
        except OSError:
            return ""

    for value in (socket.gethostname() if not ROOT else "", read("/etc/hostname")):
        add("host", value)
    for m in re.finditer(r"androidboot\.(serialno|cpuid|wifimacaddr|btmacaddr|ap_serial)=(\S+)", read("/proc/cmdline")):
        add("serial" if "addr" not in m[1] else "mac", m[2])
    for path in find("/sys/class/net/*/address"):
        if read(path).strip() != "00:00:00:00:00:00":
            add("mac", read(path))
    for path in find("/etc/NetworkManager/system-connections/*"):
        for m in re.finditer(r"(?m)^(ssid|id|psk|identity|password)=(.+)$", read(path)):
            add("wifi", m[2])
    for path in find("/var/lib/bluetooth/*/*/info"):
        add("mac", path.split("/")[-2])
        for m in re.finditer(r"(?m)^(Name|Alias)=(.+)$", read(path)):
            add("device", m[2])
    for line in read("/run/q1track/controllers").splitlines():
        add("controller", line.split(" ")[0])
    # every controller ever connected, one that was replaced since included (the list above keeps the current ones)
    for path in find("/data/vendor/misc/sensors/controllercal/*"):
        add("controller", path.split("/")[-1])
    for line in read("/etc/passwd").splitlines():
        f = line.split(":")
        if len(f) > 4 and f[2].isdigit() and 1000 <= int(f[2]) < 60000:
            add("user", f[0])
            add("user", f[4].split(",")[0])
    steam = "/home/steamos/.local/share/Steam"
    for path in find(steam + "/config/*.vdf") + find(steam + "/userdata/*/config/localconfig.vdf"):
        for m in re.finditer(r'"(AccountName|PersonaName|hostname|machinename|DeviceName|SSID)"\s+"([^"]+)"', read(path),
                             re.I):
            add("name", m[2])
    for path in find(steam + "/userdata/*"):
        add("account", os.path.basename(path))
    return found


class Scrubber:
    def __init__(self, known):
        self.labels = {value.lower(): label for value, label in known.items()}
        words = sorted(known, key=len, reverse=True)
        self.known = re.compile("|".join(map(re.escape, words)), re.I) if words else None

    def line(self, line):
        """The line without personal data, or None when it must go whole."""
        if DROP_LINE.search(line):
            return None
        if self.known:
            line = self.known.sub(lambda m: "<%s>" % self.labels.get(m[0].lower(), "hidden"), line)
        line = MOTION.sub(r"\1 <motion>", line)
        for pattern, what in PATTERNS:
            line = pattern.sub(what, line)
        return line

    def text(self, text):
        kept = [self.line(line) for line in text.splitlines()]
        return "".join(line + "\n" for line in kept if line is not None)


def journal_text(raw):
    """journalctl -o json into "seconds unit: message", without the units that say who and where."""
    out = []
    for row in raw.splitlines():
        try:
            d = json.loads(row)
            unit = d.get("_SYSTEMD_UNIT") or d.get("SYSLOG_IDENTIFIER") or "?"
            name = d.get("SYSLOG_IDENTIFIER") or unit
            msg = d.get("MESSAGE")
            if isinstance(msg, list):
                msg = bytes(msg).decode("utf-8", "replace")
            if not isinstance(msg, str):
                continue
            at = time.strftime("%m-%d %H:%M:%S", time.localtime(int(d["__REALTIME_TIMESTAMP"]) / 1e6))
        except (ValueError, KeyError, TypeError, AttributeError):
            continue
        if any(unit.startswith(u) or name.startswith(u) for u in DROP_UNITS):
            continue
        if unit in FEW_UNITS and not FEW_KEEP.search(msg):
            continue
        out.extend("%s %s: %s" % (at, unit, part) for part in msg.splitlines())
    return "\n".join(out)


def sources():
    """(name in the archive, its limit, how to read it), the most useful first: the total limit cuts the last ones."""
    def cmd(*args):
        return lambda left: run_command(list(args), min(left, COMMAND_TIMEOUT))

    def file(path, limit):
        return (path.strip("/").replace("home/steamos/.local/share/", ""), limit, lambda left: read_tail(path, limit))

    yield "status.txt", 16384, lambda left: "quest1-log: %s\n" % read_state()
    yield "system.txt", 65536, lambda left: "\n".join(
        run_command(list(c), min(left, COMMAND_TIMEOUT)) for c in (
            ("uname", "-r"), ("uptime",), ("df", "-h", "/", "/userdata", "/tmp"), ("free", "-m"),
            ("systemctl", "--failed", "--no-legend", "--no-pager"))) + "\n"
    yield file("/usr/lib/quest1/version", 4096)
    yield file("/usr/lib/quest1/components.json", 65536)
    yield "journal.txt", 4 << 20, lambda left: journal_text(run_command(
        ["journalctl", "-b", "-n", str(JOURNAL_LINES), "-o", "json", "--no-pager",
         "--output-fields=_SYSTEMD_UNIT,SYSLOG_IDENTIFIER,MESSAGE"], min(left, COMMAND_TIMEOUT)))
    yield "kernel.txt", 256 << 10, cmd("dmesg")
    # what a reboot leaves of the one before: the kernel's ring, our files on disk
    for path in find("/sys/fs/pstore/*"):
        yield file(path, 128 << 10)
    yield file("/var/log/quest1-adsp.log", 64 << 10)
    yield file("/var/log/quest1-power.log", 64 << 10)
    yield file("/userdata/quest1-sleep.log", 64 << 10)
    yield "cores.txt", 4096, lambda left: "".join(os.path.basename(p) + "\n" for p in find("/var/lib/q1-cores/core.*"))
    for path in find("/tmp/quest1-compat-*.log"):
        yield file(path, 192 << 10)
    for path in find("/tmp/steamvr/logs/*.txt"):
        if "vrlink" not in os.path.basename(path):
            yield file(path, 128 << 10)
    yield file("/var/log/quest1-map.log", 256 << 10)
    for path in find("/home/steamos/.local/share/quest1/stalls/stall-*.txt")[-5:]:
        yield file(path, 64 << 10)
    for path in find("/tmp/quest1-compat-*.log.1"):
        yield file(path, 128 << 10)
    yield file("/run/q1-restarts.log", 32 << 10)


def report(out):
    """Write the archive to the file object `out`."""
    start, total, notes = time.monotonic(), 0, []
    try:
        scrub = Scrubber(known_values())
    except Exception as e:  # without the known values only the patterns are left: say so
        scrub, _ = Scrubber({}), notes.append("known values not read (%s): patterns only" % type(e).__name__)
    with tarfile.open(fileobj=out, mode="w:gz") as tar:
        def add(name, data):
            info = tarfile.TarInfo("quest1-report/" + name)
            info.size, info.mtime, info.mode = len(data), int(time.time()), 0o644
            tar.addfile(info, io.BytesIO(data))

        for name, limit, get in sources():
            left = DEADLINE - (time.monotonic() - start)
            room = min(limit, REPORT_MAX - total)
            if left <= 0 or room < min(limit, 4096):  # a scrap of a file is no use
                notes.append("%s: left out (%s)" % (name, "out of time" if left <= 0 else "archive full"))
                continue
            try:
                text = get(left)
                # cut first (the end is what matters), then scrub from a line's start: no value is left cut in half
                if len(text) > room:
                    text = text[-room:].partition("\n")[2]
                data = scrub.text(text).encode("utf-8")[-room:]
            except FileNotFoundError:
                continue
            except Exception as e:
                notes.append("%s: not read (%s)" % (name, type(e).__name__))
                continue
            if data:
                total += len(data)
                add(name, data)
        add("notes.txt", "".join(n + "\n" for n in notes).encode("utf-8"))


def write_report(where):
    """`where`: "-" (the standard output) or a folder; the archive is new there and only root's."""
    if where == "-":
        report(sys.stdout.buffer)
        return 0
    fd, path = tempfile.mkstemp(prefix="quest1-report-", suffix=".tar.gz", dir=where)
    with os.fdopen(fd, "wb") as f:
        report(f)
    print(path)
    return 0


def main(argv):
    cmd = argv[1] if len(argv) > 1 else "status"
    if cmd in ("on", "off"):
        write_state(cmd)
        apply(cmd)
        if cmd == "off":
            print(f"quest1-log: off. {len(UNITS)} services stop logging to the journal from their next start (the next"
                  " boot); the Vulkan layer from the next program start.")
        else:
            print("quest1-log: on. The services log again from their next start (the next boot).")
        return 0
    if cmd == "follow":
        try:
            with open(FROM_PAGE) as f:
                want = f.read().strip()
        except OSError:
            return 0
        if want not in ("on", "off") or want == read_state():
            return 0
        return main([argv[0], want])
    if cmd == "apply":
        if not os.path.exists(CONF):
            write_state("on")
        apply(read_state())
        return 0
    if cmd == "report":
        return write_report(argv[2] if len(argv) > 2 else "/tmp")
    if cmd == "status":
        state = read_state()
        print(f"quest1-log: {state}")
        off = switched()
        print(f"services kept out of the journal: {len(off)} of {len(UNITS)}" + (f" ({', '.join(off)})" if off else ""))
        return 0
    print(__doc__.split("Usage:")[1].rstrip(), file=sys.stderr)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv))
