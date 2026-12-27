#!/usr/bin/env python3
"""prebuilt_plan.py: which binaries a run of prebuilt.yml has to build. Prints boot=, native= and app=true|false (for
$GITHUB_OUTPUT).

Every change of what a headset gets (a device/ script too) makes a new test version, with that commit's source tree; but the
kernel (15 min), the arm64 binaries (30 min) and the PC app are built again only when a file they are built from changed since the test
version's commit. The others are taken from it (releases.py keep); the apps attached to it stay there. A test version that lacks an app
gets them all; a pull request builds none here (pr-checks.yml does).

Any doubt (no test version, its commit is not an ancestor, a run by hand) builds everything."""
import os
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import releases  # noqa: E402

BOOT = ("kernel/", "initrd/", "recon/kernel.config", "installer/", "tools/build-boot.sh")
NATIVE = ("src/", "initrd/q1charger.c", "device/q1-vrapi-extract.sh", "tools/build-native.sh", "tools/build-encore.sh",
          "tools/native-deps.txt")
APP = ("app/", "tools/ci/app-tools.sh")


def touches(paths, changed):
    return any(c == p or (p.endswith("/") and c.startswith(p)) for c in changed for p in paths)


def plan(event, changed, apps=True):
    """(boot?, native?, app?) for an event and the files changed since what is published (None: not known). apps: it has all the PC apps."""
    ours = event != "pull_request"
    if event == "workflow_dispatch" or changed is None:
        return True, True, ours
    return touches(BOOT, changed), touches(NATIVE, changed), ours and (not apps or touches(APP, changed))


def git(*args, **kw):
    return subprocess.run(["git", *args], stdout=subprocess.PIPE, check=True, **kw).stdout


def published():
    with tempfile.TemporaryDirectory() as t:
        releases.GitHub().download(releases.TEST, releases.MANIFEST, t)
        return releases.read_manifest(t)


def changed_since(base):
    git("merge-base", "--is-ancestor", base, "HEAD")
    return git("diff", "--name-only", base, "HEAD").decode().splitlines()


def main():
    event, apps = os.environ.get("GITHUB_EVENT_NAME", ""), True
    try:
        if event != "pull_request":
            apps = set(releases.APPS) <= set(releases.GitHub().assets(releases.TEST))
        base = os.environ.get("BASE") if event == "pull_request" else published()["commit"]
        changed = changed_since(base)
    except (OSError, subprocess.CalledProcessError, ValueError, KeyError, TypeError) as e:
        print("not known what changed since the test version: %s" % e, file=sys.stderr)
        changed = None
    for name, build in zip(("boot", "native", "app"), plan(event, changed, apps)):
        print("%s=%s" % (name, str(build).lower()))


if __name__ == "__main__":
    main()
