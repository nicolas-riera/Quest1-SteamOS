#!/usr/bin/env python3
"""sources_check.py: is everything installer/sources.json pins still on its owner's server, and still the pinned file? Asked
with the installer's own code and as few bytes as possible (package databases, the metadata of Meta's updates, the start of
the big files). Not covered: that every byte is still there, which full-image.yml's whole install tells once a week."""
import json
import os
import sys
import tempfile
import urllib.request

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "installer"))
import parts  # noqa: E402
import payload  # noqa: E402
import q1net  # noqa: E402


def size_of(url):
    """A file's size, from the answer to a request for its first byte."""
    def get():
        q = urllib.request.Request(url, headers=dict(q1net.UA, Range="bytes=0-0"))
        with urllib.request.urlopen(q, timeout=60) as r:
            if r.status != 206:
                raise q1net.Error("%s: this server does not send parts of a file" % url)
            return int(r.headers["Content-Range"].rsplit("/", 1)[1])
    return q1net.retrying(url.rsplit("/", 1)[-1], get)


def big_file(src):
    n = size_of(src["url"])
    if n != src["size"]:
        raise q1net.Error("%s: %d bytes, %d expected" % (src["url"], n, src["size"]))
    return "%d MB" % (n / 1e6)


def small_file(src):
    """The whole file, from each of its addresses: a cloud drive that refuses a file (Google's "Quota exceeded" page) still tells its right size
    when asked for one byte, so that nobody saw on 2026-12-28 that no headset got it any more. One address that has it is enough for an install."""
    urls, gone = [src["url"]] + src["mirrors"], []
    with tempfile.TemporaryDirectory() as t:
        for i, url in enumerate(urls):
            try:
                q1net.fetch(url, os.path.join(t, str(i)), src["sha256"], src["size"])
            except (q1net.Error, OSError) as e:
                gone.append("%s: %s" % (url, e))
    if len(gone) == len(urls):
        raise q1net.Error("; ".join(gone))
    for g in gone:
        print("%sone address of %d: %s" % ("::warning::" if os.environ.get("GITHUB_ACTIONS") else "gone    ", len(urls), g), flush=True)
    return "%d kB, whole, from %d of %d addresses" % (src["size"] / 1000, len(urls) - len(gone), len(urls))


def databases(src):
    for repo, want in src["db_sha256"].items():
        q1net.read_url(src["server"].format(repo=repo) + repo + ".db", want)
    return ", ".join(src["db_sha256"])


def steam(src):
    text = q1net.read_url(src["cdn"] + src["channel"]).decode()
    if '"version"' not in text:
        raise q1net.Error("%s: not a list of Steam's packages" % src["channel"])
    return "%d bytes of manifest" % len(text)


def frame(src):
    return "%d MB" % (size_of("%s%s/deckard-%s-%s.raucb" % (src["base"], src["buildid"], src["buildid"], src["version"])) / 1e6)


def ota(src):
    p = payload.Payload(src, q1net.Remote())  # checks the metadata's pinned hash
    return "%s, %d partitions" % (big_file(src), len(p.parts))


def hud(src):
    """The Frame's performance overlay, whole: taken out of the image as an install does it."""
    with tempfile.TemporaryDirectory() as t:
        parts.frame_hud(src, t)
    return "%d files" % len(src["frame_hud"]["files"])


CHECKS = {"holo_rootfs": big_file, "holo_packages": databases, "steam_client": steam, "steam_frame_ota": frame,
          "meta_ota": ota, "hands_v72": ota,
          "charger_font": small_file, "sense_models": small_file, "frame_hud": hud}


def main():
    with open(os.path.join(ROOT, "installer", "sources.json"), encoding="utf-8") as f:
        src = json.load(f)
    bad = 0
    for name, check in CHECKS.items():
        try:
            print("ok      %-16s %s" % (name, check(src if check is hud else src[name])), flush=True)
        except (q1net.Error, parts.frame_ota.Error, parts.btrfsread.Error, OSError, KeyError, ValueError) as e:
            bad += 1
            print("%s%s: %s" % ("::error::" if os.environ.get("GITHUB_ACTIONS") else "FAILED  ", name, e), flush=True)
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
