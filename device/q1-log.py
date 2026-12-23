#!/usr/bin/env python3
"""quest1-log: one switch for our logs (issue #116, docs/rootfs-build.md "Logs").

on (with no setting; the normal install sets off): our services write to the journal (volatile: in RAM, 64 MB at most, device/native-setup.sh), the
Vulkan layer to /tmp/quest1-compat-<program>.log (1 MB, then one older copy: src/vklayer-steamvr/quest1_logcap.h).

off: our services' output no longer reaches the journal (a LogLevelMax=notice drop-in each: lines below notice go,
which is all of a plain stdout or stderr line), and the layer logs nothing. A drop-in takes effect when its service
starts again (the next boot); the layer reads the setting when a program starts. No core dump is written either
(q1-core, device/holo-perf.sh: a process's memory), nor the ADSP crash log (/var/log/quest1-adsp.log, holo-audio.sh).

Not switched, because something reads it to work: android-ovrstub's output (holo-android-tracking.sh waits for its
"client registered"), the map events fakelogd copies to /var/log/quest1-map.log for q1anchord (written to the file,
not through the journal; 4 MB and one older copy), the sleep log (/userdata/quest1-sleep.log, ~64 kB at most).

Who sets it: the install (installer/update.py fresh --logs: off for the normal install, on for closed testing), this
command, and SteamVR's "Oculus Quest" page ("Logs"): the driver shows the setting there and writes a change to
/tmp/quest1-logs, which q1-log.path (device/holo-logs.sh) hands to `quest1-log follow`.

Usage: quest1-log on|off    set it
       quest1-log status    print it, and the services it switches
       quest1-log apply     write the drop-ins the setting asks for (the install runs it; no setting yet: on)
       quest1-log follow    take the page's choice from /tmp/quest1-logs (q1-log.service)
"""
import os
import subprocess
import sys

CONF = "/etc/quest1/log.conf"
FROM_PAGE = "/tmp/quest1-logs"  # written by the SteamVR driver (user steamos): "on" or "off"
UNITS_DIR = "/etc/systemd/system"
DROPIN = "zz-quest1-log.conf"
DROPIN_TEXT = "# quest1-log off (device/q1-log.py, issue #116)\n[Service]\nLogLevelMax=notice\n"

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
    q1-camoverlay q1-cpuset q1-cpuset-quick q1-dumps-trim q1-handviz q1-hangwatch q1-log q1-mains q1-memguard
    q1-oobe-done q1-pairing q1-perfhud q1-ptprovider q1-qam q1-shmclean q1-steamos-manager q1-steamui-patch
    q1-wifikeys q1-wifipower q1-wmr
    quest1-aecgate quest1-apps quest1-battery quest1-bluetooth quest1-bootlogo quest1-bootsplash quest1-carry
    quest1-charge-poweroff quest1-chargesound quest1-cpufreq quest1-frame-dashboard quest1-io quest1-jack quest1-led
    quest1-powerbutton quest1-prefetch quest1-radios quest1-steamvr quest1-swapfile quest1-update quest1-update-confirm
    quest1-video-nodes quest1-volkeys quest1-vrsession quest1-zram
""".split())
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
        d = os.path.join(UNITS_DIR, unit + ".d")
        path = os.path.join(d, DROPIN)
        if state == "off":
            try:
                with open(path) as f:
                    same = f.read() == DROPIN_TEXT
            except OSError:
                same = False
            if not same:
                os.makedirs(d, exist_ok=True)
                with open(path, "w") as f:
                    f.write(DROPIN_TEXT)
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
