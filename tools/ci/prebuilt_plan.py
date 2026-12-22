#!/usr/bin/env python3
"""prebuilt_plan.py: which of the prebuilt branch's files a run of prebuilt.yml has to build, and which it can keep.

The branch is what headsets update from: its manifest names one commit, with that commit's source tree, binaries and boot
images. So every change of what a headset gets (a device/ script too) publishes a new one; but the kernel (15 min) and the
arm64 binaries (30 min) are built again only when a file they are built from changed since the published commit.

    prebuilt_plan.py plan            prints boot=true|false and native=true|false (for $GITHUB_OUTPUT)
    prebuilt_plan.py keep DIR        puts the published files that DIR lacks into it, checked against their manifest

Any doubt (no published branch, its commit is not an ancestor, a run by hand) builds everything."""
import hashlib
import json
import os
import subprocess
import sys

BOOT = ("kernel/", "initrd/", "recon/kernel.config", "installer/", "tools/build-boot.sh")
NATIVE = ("src/", "initrd/q1charger.c", "device/q1-vrapi-extract.sh", "tools/build-native.sh", "tools/native-deps.txt")
BRANCH = "refs/remotes/origin/prebuilt"
FILES = ("native-arm64.tar.zst", "boot-native-holo.img", "installer.img")


def touches(paths, changed):
    return any(c == p or (p.endswith("/") and c.startswith(p)) for c in changed for p in paths)


def plan(event, changed):
    """(boot?, native?) for an event and the files changed since what is published (None: not known)."""
    if event == "workflow_dispatch" or changed is None:
        return True, True
    return touches(BOOT, changed), touches(NATIVE, changed)


def git(*args, **kw):
    return subprocess.run(["git", *args], stdout=subprocess.PIPE, check=True, **kw).stdout


def published():
    git("fetch", "-q", "--depth", "1", "origin", "+refs/heads/prebuilt:" + BRANCH)
    return json.loads(git("show", BRANCH + ":manifest.json"))


def changed_since(base):
    git("merge-base", "--is-ancestor", base, "HEAD")
    return git("diff", "--name-only", base, "HEAD").decode().splitlines()


def main():
    if sys.argv[1] == "plan":
        event = os.environ.get("GITHUB_EVENT_NAME", "")
        try:
            base = os.environ.get("BASE") if event == "pull_request" else published()["commit"]
            changed = changed_since(base)
        except (subprocess.CalledProcessError, ValueError, KeyError, TypeError) as e:
            print("not known what changed since the published build: %s" % e, file=sys.stderr)
            changed = None
        for name, build in zip(("boot", "native"), plan(event, changed)):
            print("%s=%s" % (name, str(build).lower()))
        return
    man, out = published(), sys.argv[2]
    os.makedirs(out, exist_ok=True)
    for f in FILES:
        p = os.path.join(out, f)
        if os.path.exists(p):
            continue
        data = git("show", "%s:%s" % (BRANCH, f))
        if hashlib.sha256(data).hexdigest() != man["files"][f]["sha256"]:
            sys.exit("%s on the prebuilt branch does not match its manifest" % f)
        with open(p, "wb") as o:
            o.write(data)
        print("kept from %s: %s" % (man["commit"][:7], f))


if __name__ == "__main__":
    main()
