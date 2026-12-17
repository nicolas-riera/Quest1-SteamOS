#!/usr/bin/env python3
"""q1-mains: the mains frequency Meta's tracking cameras are set for (#104, docs/tracking-6dof.md "Mains frequency").

Lamps on 50 Hz mains flicker at 100 Hz; the cameras at 30 frames a second see that as a 10 Hz pulse of the picture's
brightness (measured 2026-12-17 under the room's lamps: 1.2 of a mean level of 82, 50 times the noise). Meta's
trackingservice reads the Oculus preference `electric_grid_line_frequency` (50 or 60; anything else: not set), then
`detected_electric_grid_line_frequency`, then takes 60; at 50 the cameras run at 25 frames a second, where the
flicker does not beat (0.02, the noise). On Android a Meta service sets the detected value; nothing does here.

The setting (driver_quest1/mainsFrequency on SteamVR's "Oculus Quest" page) reaches this script as /tmp/quest1-mains,
"auto", "50" or "60", through q1-mains.path. Auto takes the frequency from the time zone's country. The value
reaches trackingservice at once (it listens to both preferences), but the cameras take it only when they start
again: when it changed, ovrstub pauses them for a second (SIGWINCH, src/ovrstub) and puts its power state back.

Usage: q1-mains [apply]    apply /tmp/quest1-mains (missing: auto)
       q1-mains guess      print the time zone, its country and the frequency Auto would take
"""
import os
import re
import subprocess
import sys

SETTING = "/tmp/quest1-mains"
ZONEINFO = "/usr/share/zoneinfo"
KEY, DETECTED = "electric_grid_line_frequency", "detected_electric_grid_line_frequency"

# Countries on 60 Hz mains (ISO 3166 codes of zone.tab); every other one is on 50 Hz. Japan is split (east 50 Hz,
# west 60 Hz) and has one time zone: Auto takes Tokyo's 50, the setting picks 60 for the west.
SIXTY = set("""
    AG AI AS AW BM BR BS BZ CA CO CR CU DO EC FM GT GU GY HN HT KN KP KR KY LR MF MH MP MS MX NI PA PE PH PR PW SA
    SR SV SX TC TT TW UM US VE VG VI BL
""".split())


def zone(localtime="/etc/localtime"):
    """The time zone's name (Europe/Paris), or None."""
    try:
        target = os.readlink(localtime)
    except OSError:
        try:
            with open("/etc/timezone") as f:
                return f.read().strip() or None
        except OSError:
            return None
    i = target.find("zoneinfo/")
    return target[i + len("zoneinfo/"):] if i >= 0 else None


def country(name, zoneinfo=ZONEINFO):
    """The country code of a time zone, from zone.tab; a link (US/Eastern) is followed through tzdata.zi."""
    if not name:
        return None
    tab = {}
    try:
        with open(os.path.join(zoneinfo, "zone.tab")) as f:
            for line in f:
                if line.startswith("#"):
                    continue
                p = line.split("\t")
                if len(p) >= 3:
                    tab[p[2].strip()] = p[0]
    except OSError:
        return None
    links = {}
    try:
        with open(os.path.join(zoneinfo, "tzdata.zi")) as f:
            for line in f:
                if line.startswith("L "):
                    p = line.split()
                    if len(p) == 3:
                        links[p[2]] = p[1]
    except OSError:
        pass
    for _ in range(4):
        if name in tab:
            return tab[name]
        if name not in links:
            return None
        name = links[name]
    return None


def guess(cc):
    """The frequency of a country; unknown (UTC, no time zone): 60, what trackingservice takes without a value."""
    if cc is None:
        return 60
    return 60 if cc in SIXTY else 50


def wanted(setting, auto_hz):
    """The two preferences for a setting ("auto", "50", "60"): (electric_grid_line_frequency, detected...)."""
    setting = (setting or "auto").strip()
    if setting in ("50", "60"):
        return int(setting), auto_hz
    return -1, auto_hz


def effective(electric, detected):
    """What trackingservice takes: the setting, else the detected value, else 60 (read in its code)."""
    if electric in (50, 60):
        return electric
    if detected in (50, 60):
        return detected
    return 60


# --- the preferences, through Meta's own oculuspreferences in the tracking stack's environment ---
ENV = {"ANDROID_ROOT": "/system", "ANDROID_DATA": "/data", "ANDROID_RUNTIME_ROOT": "/apex/com.android.runtime"}


def prefs(*args):
    """oculuspreferences with the stack's property area (holo-android-tracking cli does the same); its output."""
    cmd = ["unshare", "-m", "sh", "-c",
           'mount --bind /run/q1track/__properties__ /dev/__properties__ && exec "$@"', "sh",
           "env"] + [f"{k}={v}" for k, v in ENV.items()] + ["/system/bin/oculuspreferences"] + list(args)
    r = subprocess.run(cmd, capture_output=True, text=True, timeout=20)
    return r.stdout


def get(key):
    """An integer preference, or None (not set, settingsserver not running)."""
    m = re.search(r"\[" + re.escape(key) + r" : (-?\d+)\] retrieved successfully", prefs("--get", key))
    return int(m.group(1)) if m else None


def put(key, value):
    return f"[{key} : {value}] stored successfully" in prefs("--set", key, str(value))


def active(unit):
    return subprocess.run(["systemctl", "is-active", "-q", unit]).returncode == 0


def restart_cameras():
    """ovrstub: SLEEP, then its power state back a second later (cancelled by a standby meanwhile)."""
    subprocess.run(["systemctl", "kill", "--kill-whom=main", "-s", "SIGWINCH", "android-ovrstub.service"])


def apply(setting_path=SETTING):
    try:
        with open(setting_path) as f:
            setting = f.read()
    except OSError:
        setting = "auto"
    if not active("android-settingsserver.service"):
        print("q1-mains: settingsserver not running, nothing to do")
        return 0
    name = zone()
    cc = country(name)
    want_e, want_d = wanted(setting, guess(cc))
    cur_e, cur_d = get(KEY), get(DETECTED)
    if cur_e is None and cur_d is None:
        print("q1-mains: the preferences cannot be read")
        return 1
    for key, cur, want in ((KEY, cur_e, want_e), (DETECTED, cur_d, want_d)):
        if cur != want and not put(key, want):
            print(f"q1-mains: {key} could not be set to {want}")
            return 1
    before, after = effective(cur_e, cur_d), effective(want_e, want_d)
    print(f"q1-mains: setting {setting.strip() or 'auto'}, time zone {name} ({cc}): {after} Hz"
          + (f" (was {before} Hz)" if before != after else ""))
    if before != after and active("android-trackingservice.service"):
        restart_cameras()
        print("q1-mains: cameras paused for a second to take it")
    return 0


def main(argv):
    if len(argv) > 1 and argv[1] == "guess":
        name = zone()
        cc = country(name)
        print(f"{name} {cc} {guess(cc)} Hz")
        return 0
    return apply()


if __name__ == "__main__":
    sys.exit(main(sys.argv))
