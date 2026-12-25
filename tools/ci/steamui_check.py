#!/usr/bin/python3
"""steamui_check.py [CHANNEL...]: does the Steam client that Valve gives out now still have everything device/q1-steamui-patch.py hooks?

The headset takes Steam's updates by itself, and a hook that is gone leaves Steam as Valve ships it: nothing breaks, but the dashboard's page
is drawn at 1920x1080 again, or the keyboard types nothing. This says so the day Valve changes it. It reads the client's scripts from Valve's
update server (43 MB, checked against the manifest's hash) in memory, and writes and keeps nothing of them. The flag's value is read
by the service's own function. A name that is there is no proof that the patch works, one that is gone is a proof that it does not:
the headset's journal has the last word (`journalctl -u q1-steamui-patch`)."""
import hashlib
import importlib.util
import io
import json
import os
import re
import sys
import tempfile
import urllib.request
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PACKAGE = "steamui_websrc_all"


def service():
    spec = importlib.util.spec_from_file_location("q1_steamui_patch", ROOT / "device" / "q1-steamui-patch.py")
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    return m


def get(url):
    with urllib.request.urlopen(url, timeout=120) as r:
        return r.read()


def package(manifest):
    """(version, file, sha256) of the scripts' package"""
    version = re.search(r'"version"\s+"(\d+)"', manifest)
    entry = re.search(r'"%s"\s*\{(.*?)\}' % PACKAGE, manifest, re.S)
    if not version or not entry:
        raise ValueError("no version or no %s in the manifest" % PACKAGE)
    f = dict(re.findall(r'"(\w+)"\s+"([^"]*)"', entry[1]))
    return version[1], f["file"], f["sha2"]


def check(m, scripts):
    """`scripts`: the texts, bytes. {patch: what is missing, or None}"""
    left = {name: set(words) for name, words in m.SCRIPTS_SAY.items()}
    with tempfile.TemporaryDirectory() as d:  # (only the ones that name the flag: flag_value reads files)
        os.mkdir(d + "/steamui")
        for i, text in enumerate(scripts):
            for words in left.values():
                words -= {w for w in words if w.encode() in text}
            if b"DisableDPIScale" in text:
                Path(d, "steamui", "%d.js" % i).write_bytes(text)
        why = m.flag_value(d)[1]
    out = {name: "gone from the scripts: " + ", ".join(sorted(words)) if words else None for name, words in left.items()}
    out[m.PAGE_SIZE] = out[m.PAGE_SIZE] or why
    return out


def main():
    src = json.loads((ROOT / "installer" / "sources.json").read_text(encoding="utf-8"))["steam_client"]
    m, bad = service(), 0
    for channel in sys.argv[1:] or [src["channel"]]:
        version, name, sha = package(get(src["cdn"] + channel).decode("utf-8", "replace"))
        data = get(src["cdn"] + name)
        if hashlib.sha256(data).hexdigest() != sha:
            sys.exit("%s: not the file of the manifest" % name)
        with zipfile.ZipFile(io.BytesIO(data)) as z:
            found = check(m, (z.read(n) for n in z.namelist() if n.endswith(".js")))
        for patch, missing in found.items():
            print("Steam %s (%s): %s: %s" % (version, channel, patch, missing or "found"))
            bad += missing is not None
    if bad:
        print("::error::%d of q1-steamui-patch's hooks are not in this Steam any more (device/q1-steamui-patch.py)" % bad)
    return bad != 0


if __name__ == "__main__":
    sys.exit(main())
