#!/usr/bin/env python3
"""pack-local.py: a version of the system out of what is here, for a headset on the USB cable (app/README.md, "Trying what you
changed"). The app then offers it, "Dev (local)" and its commit: to install, and to update a headset that runs SteamOS.

    pack-local.py [--files DIR] [--out DIR]

The source tree is the working copy: changes that are not committed yet are in it, new files once `git add` knows them. The binaries
(boot-native-holo.img, native-arm64.tar.zst, installer.img) are those of DIR (out/); what it lacks comes from the test version on
GitHub, else from the last release, checked. A change of device/ or installer/ needs no build at all: the headset's own update
takes installer/ from the tree. The one that installs from the PC is in installer.img."""
import argparse
import os
import shutil
import subprocess
import sys
import tempfile
import urllib.error
import urllib.request

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools", "ci"))
import json

import releases

PLACES = ("releases/download/test/", "releases/latest/download/")
REPO = "https://github.com/nicolas-riera/Quest1-SteamOS/"


def working_copy(root=ROOT):
    """A commit of the files as they are now, and whether it differs from the last one. No branch, no file and no stash changes."""
    def git(*a):
        return subprocess.run(["git", "-C", root, *a], stdout=subprocess.PIPE, check=True).stdout.decode().strip()
    now = git("stash", "create")
    return now or git("rev-parse", "HEAD"), bool(now)


def published(names, folder, repo=REPO):
    """These binaries of the test version, or of the last release, each the one its manifest names. Says which."""
    for place in PLACES:
        try:
            with urllib.request.urlopen(repo + place + releases.MANIFEST, timeout=30) as r:
                man = json.load(r)
            for n in names:
                p = os.path.join(folder, n)
                with urllib.request.urlopen(repo + place + n, timeout=60) as r, open(p, "wb") as f:
                    shutil.copyfileobj(r, f)
                if releases.sha256(p) != man["files"][n]["sha256"]:
                    raise SystemExit("%s: not the file its manifest names" % n)
            return "%s (%s)" % ("the test version" if "test" in place else "the last release", man["commit"][:7])
        except urllib.error.HTTPError as e:
            if e.code != 404:
                raise
    raise SystemExit("nothing is published yet: build %s (AGENTS.md, section 5)" % ", ".join(names))


def pack(files, out, root=ROOT, fetch=published):
    """The folder the app takes, made beside and put in place whole: an app that looks meanwhile sees the old one or the new one."""
    commit, changed = working_copy(root)
    with tempfile.TemporaryDirectory(dir=os.path.dirname(os.path.abspath(out)) or ".") as t:
        got, new = os.path.join(t, "files"), os.path.join(t, "new")
        os.mkdir(got)
        have = [n for n in releases.BINARIES if os.path.isfile(os.path.join(files, n))]
        for n in have:
            shutil.copyfile(os.path.join(files, n), os.path.join(got, n))
        lacks = [n for n in releases.BINARIES if n not in have]
        origin = fetch(lacks, got) if lacks else None
        releases.pack(got, new, commit, root)
        shutil.rmtree(out, ignore_errors=True)
        os.replace(new, out)
    return commit, changed, have, lacks, origin


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0], epilog=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--files", default=os.path.join(ROOT, "out"), help="the folder with what was built here (out)")
    ap.add_argument("--out", default=os.path.join(ROOT, "out", "local"), help="where the version goes (out/local, where the app looks)")
    a = ap.parse_args()
    os.makedirs(os.path.dirname(os.path.abspath(a.out)), exist_ok=True)
    commit, changed, have, lacks, origin = pack(a.files, a.out)
    print("Dev (local) %s%s: %s" % (commit[:7], ", with changes that are not committed" if changed else "", a.out))
    if have:
        print("  built here: %s" % ", ".join(have))
    if lacks:
        print("  from %s: %s" % (origin, ", ".join(lacks)))


if __name__ == "__main__":
    main()
