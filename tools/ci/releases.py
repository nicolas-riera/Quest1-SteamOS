#!/usr/bin/env python3
"""releases.py: the versions of the system on GitHub's releases page, which is where headsets install and update from
(installer/update.py, docs/updates.md). Used by the workflows; needs `gh` with GH_TOKEN, and GITHUB_REPOSITORY.

    releases.py pack FILES OUT [--commit C]   a version's folder: FILES' binaries, the commit's source tree, manifest.json
    releases.py keep DIR                      the test version's binaries that DIR lacks, checked (nothing changed in them)
    releases.py candidate DIR [--app FILE..]  puts a packed folder in the test version (the prerelease "test"), and the PC apps that were
                                              built; the others it has stay
    releases.py fetch TAG DIR                 a version's files, checked
    releases.py mark STATE DIR                GitHub's verdict on the packed folder DIR: success or failure
    releases.py ready --tried COMMIT          everything that would refuse a draft, asked before the PC apps are built; prints the
                                              release's number and the commit they are built from
    releases.py draft --tried COMMIT --app..  the test version as a draft release, unchanged, if nothing speaks against it: its
                                              text, title and number can then be edited on GitHub, which publishes it
    releases.py accept TAG LOGIN              a release that was just published: withdrawn if it is not what was tested, or if
                                              LOGIN is not a code owner
    releases.py withdraw TAG                  a release is no longer offered; the one before is again
    releases.py last                          the last release's tag, or an empty line
    releases.py owner LOGIN                   refuses anyone who is not in .github/CODEOWNERS
    releases.py verify TAG                    what a headset sees: TAG is the last release and its files are whole

A push only ever replaces the test version. A release is made by a code owner alone (.github/workflows/release.yml), out of
the very files that were tested: the verdict names the sha256 of their manifest, which holds the sha256 of each file."""
import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
BINARIES = ("native-arm64.tar.zst", "boot-native-holo.img", "installer.img")
FILES = BINARIES + ("tree.zip",)
MANIFEST = "manifest.json"
# the PC app, the pictures of its mockup and the website: 14 MB of the 20 of a tree that each headset downloads
NOT_FOR_HEADSETS = (":(exclude)app", ":(exclude)docs/app-mockup", ":(exclude)site")
# the PC app, attached to each release and to the test version (--app FILE, by these names), not part of the manifest. The first lines of a
# release's text are a button for each: nobody has to look for it in the list of files at the end
APPS = {"Quest1-SteamOS.exe": ("Windows", "0078D4"), "Quest1-SteamOS-x86_64.AppImage": ("Linux GUI", "E95420"),
        "q1steamos": ("Linux CLI", "E95420"), "Quest1-SteamOS.dmg": ("macOS", "555555")}
# the features, a line each, all releases together: a release's text has the lines that the last one did not have
NOTES = "docs/release-notes.md"
TEST = "test"
VERDICT = "whole-system"    # the commit status that full-image.yml sets on a version it tested
UNIT = "pr-checks.yml"
WITHDRAWN = " (withdrawn)"


class Refused(Exception):
    pass


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for b in iter(lambda: f.read(1 << 20), b""):
            h.update(b)
    return h.hexdigest()


def git(*args):
    return subprocess.run(["git", "-C", ROOT, *args], stdout=subprocess.PIPE, check=True).stdout.decode().strip()


class GitHub:
    """What is needed of `gh`. The tests put a stand-in in its place."""

    def __init__(self, repo=None):
        self.repo = repo or os.environ["GITHUB_REPOSITORY"]

    def gh(self, *args):
        r = subprocess.run(["gh", *args], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, encoding="utf-8")
        if r.returncode:
            raise OSError("gh %s: %s" % (" ".join(args[:3]), r.stderr.strip()[:400]))
        return r.stdout

    def releases(self):
        """[{tag, prerelease, draft, title}], the newest first."""
        out = self.gh("api", "--paginate", "repos/%s/releases?per_page=100" % self.repo, "--jq",
                      ".[] | {tag: .tag_name, prerelease, draft, title: .name} | tojson")
        return [json.loads(l) for l in out.splitlines() if l]

    def download(self, tag, name, folder):
        self.gh("release", "download", tag, "-R", self.repo, "-p", name, "-D", folder, "--clobber")

    def assets(self, tag):
        """The names of its files."""
        return [a["name"] for a in json.loads(self.gh("release", "view", tag, "-R", self.repo, "--json", "assets"))["assets"]]

    def asset(self, tag, name):
        """What GitHub says of a release's file: its digest ("sha256:..."), the release's day (2026-12-31)."""
        r = json.loads(self.gh("release", "view", tag, "-R", self.repo, "--json", "assets,publishedAt"))
        return {"digest": next(a["digest"] for a in r["assets"] if a["name"] == name), "date": r["publishedAt"][:10]}

    def upload(self, tag, *paths):
        self.gh("release", "upload", tag, *paths, "-R", self.repo, "--clobber")

    def delete_asset(self, tag, name):
        self.gh("release", "delete-asset", tag, name, "-y", "-R", self.repo)

    def notes(self, tag):
        return json.loads(self.gh("release", "view", tag, "-R", self.repo, "--json", "body"))["body"]

    def people(self, before, commit):
        """The accounts that have commits in commit and not in before (None: in all of them), who has the most first; no bots."""
        what, each = ("compare/%s...%s?" % (before, commit), ".commits[]") if before else ("commits?sha=%s&" % commit, ".[]")
        out = self.gh("api", "--paginate", "repos/%s/%sper_page=100" % (self.repo, what), "--jq",
                      each + ' | .author | select(.type? == "User") | .login').split()
        return sorted(dict.fromkeys(out), key=out.count, reverse=True)

    def pulls(self, before, commit):
        """The pull requests whose merge is in commit and not in before (None: all), one into another's branch too: [(number, title, account)],
        the first merged first; no bots'. GitHub's own list ("generate notes") counts from the last tag, which here is the test version's."""
        held = set(git("rev-list", *(["^" + before] if before else []), commit).split())
        out = self.gh("api", "--paginate", "repos/%s/pulls?state=closed&per_page=100" % self.repo, "--jq",
                      '.[] | select(.merged_at != null and .user.type == "User") | [.merged_at, .merge_commit_sha, .number, .title, .user.login] | tojson')
        return [tuple(p[2:]) for p in sorted(json.loads(l) for l in out.splitlines() if l) if p[1] in held]

    def create(self, tag, commit, title, notes, kind):
        self.gh("release", "create", tag, "-R", self.repo, "--target", commit, "--title", title, "--notes", notes, "--" + kind)

    def edit(self, tag, *args):
        self.gh("release", "edit", tag, "-R", self.repo, *args)

    def delete(self, tag):
        self.gh("release", "delete", tag, "-y", "-R", self.repo)

    def verdict(self, commit):
        """(state, description) of the last whole-system test of this commit, or (None, "")."""
        for s in json.loads(self.gh("api", "repos/%s/commits/%s/statuses?per_page=100" % (self.repo, commit))):
            if s["context"] == VERDICT:  # the newest first
                return s["state"], s["description"] or ""
        return None, ""

    def set_verdict(self, commit, state, description, url):
        self.gh("api", "-X", "POST", "repos/%s/statuses/%s" % (self.repo, commit), "-f", "state=" + state, "-f",
                "context=" + VERDICT, "-f", "description=" + description, *(["-f", "target_url=" + url] if url else []))

    def unit_tests(self, commit):
        """How the unit tests of the push of this commit ended: success, failure..., or None (not yet, or never)."""
        runs = json.loads(self.gh("api", "repos/%s/actions/workflows/%s/runs?head_sha=%s&per_page=20" %
                                  (self.repo, UNIT, commit)))["workflow_runs"]
        runs = [r for r in runs if r["event"] != "pull_request"]
        return runs[0]["conclusion"] if runs else None


# --- a version's folder ----------------------------------------------------------------------------------------------
def pack(files, out, commit="HEAD", root=ROOT):
    """The commit's source tree and the binaries, with the manifest that names them all."""
    commit = subprocess.run(["git", "-C", root, "rev-parse", commit + "^{commit}"], stdout=subprocess.PIPE,
                            check=True).stdout.decode().strip()
    os.makedirs(out, exist_ok=True)
    for f in BINARIES:
        shutil.copyfile(os.path.join(files, f), os.path.join(out, f))
    subprocess.run(["git", "-C", root, "archive", "--format=zip", "--prefix=repo/", "-o",
                    os.path.abspath(os.path.join(out, "tree.zip")), commit, "--", ".", *NOT_FOR_HEADSETS], check=True)
    man = {"commit": commit, "files": {f: {"size": os.path.getsize(os.path.join(out, f)), "sha256": sha256(os.path.join(out, f))}
                                       for f in FILES}}
    with open(os.path.join(out, MANIFEST), "w", encoding="utf-8", newline="\n") as f:
        json.dump(man, f, indent=1)
        f.write("\n")
    return man


def read_manifest(folder):
    with open(os.path.join(folder, MANIFEST), encoding="utf-8") as f:
        return json.load(f)


def check(folder, names=FILES):
    """The folder's manifest, once each of these files is what it says."""
    man = read_manifest(folder)
    for f in names:
        p, want = os.path.join(folder, f), man["files"][f]
        if os.path.getsize(p) != want["size"] or sha256(p) != want["sha256"]:
            raise Refused("%s is not the file its manifest names" % f)
    return man


def fetch(hub, tag, folder, names=FILES, tries=1, wait=10):
    """tries: how often it is asked for. A push to main replaces the test version's files one after the other, for some 15 s: one is missing
    then, or is not the manifest's (2026-12-26: a run that had passed failed on that at its verdict)."""
    os.makedirs(folder, exist_ok=True)
    for left in range(tries - 1, -1, -1):
        try:
            for f in (MANIFEST, *names):
                hub.download(tag, f, folder)
            return check(folder, names)
        except (OSError, Refused) as e:
            if not left:
                raise
            print("%s: asked for again in %d s" % (e, wait), file=sys.stderr)
            time.sleep(wait)


def keep(hub, folder):
    """The binaries this run did not build, because nothing they are made from changed: those of the test version."""
    missing = [f for f in BINARIES if not os.path.exists(os.path.join(folder, f))]
    if not missing:
        return
    with tempfile.TemporaryDirectory() as t:
        man = fetch(hub, TEST, t, missing)
        os.makedirs(folder, exist_ok=True)
        for f in missing:
            shutil.move(os.path.join(t, f), os.path.join(folder, f))
            print("kept from %s: %s" % (man["commit"][:7], f))


TEST_NOTES = """The version being tested for the next release, replaced by each push to main that changes what a headset gets. \
Headsets are not offered it, except those set to it (`quest1-update channel test`). It may not start.

%sBuilt from %s."""


def since(hub, notes):
    """The last release's (tag, commit) or two None; what is new since, what is fixed since. notes: the page (written)"""
    before = (None, None)
    for r in stable(hub)[:1]:
        with tempfile.TemporaryDirectory() as o:
            hub.download(r["tag"], MANIFEST, o)
            before = r["tag"], read_manifest(o)["commit"]
    old, page = notes(before[1]) if before[1] else "", notes()
    return (before, *([n for n in features(page, k) if n not in features(old, k)] for k in (False, True)), bool(old))


def candidate(hub, folder, apps=(), notes=None):
    """The test version's files are replaced. Its manifest goes first and comes back last: in between there is no test
    version to find, rather than one whose files do not match. apps: the PC apps, all or none (the ones it has are still right)."""
    names = [os.path.basename(a) for a in apps]
    if names and sorted(names) != sorted(APPS):
        raise Refused("the test version has these PC apps: %s; not: %s" % (", ".join(APPS), ", ".join(names)))
    man = check(folder)
    news = ""
    try:  # (nothing rather than everything when the last release's page is not in this clone; and never a build without its test version for it)
        (tag, _), new, fixed, known = since(hub, notes or written)
        for name, lines in ((("Since %s" % tag, new), ("Fixed since %s" % tag, fixed)) if known else ()):
            news += "## %s\n\n%s\n\n" % (name, "\n".join("- " + n for n in lines)) if lines else ""
    except (OSError, ValueError, KeyError) as e:
        print("no list of what is new: %s" % e, file=sys.stderr)
    title, notes = "Test version (%s)" % man["commit"][:7], TEST_NOTES % (news, man["commit"])
    if not any(r["tag"] == TEST for r in hub.releases()):
        hub.create(TEST, man["commit"], title, notes, "prerelease")
    else:
        try:
            hub.delete_asset(TEST, MANIFEST)
        except OSError as e:  # an earlier run stopped here
            print(e, file=sys.stderr)
    hub.upload(TEST, *[os.path.join(folder, f) for f in FILES], *apps)
    hub.upload(TEST, os.path.join(folder, MANIFEST))
    hub.edit(TEST, "--title", title, "--notes", notes, "--prerelease")
    print("the test version is %s" % man["commit"][:7])


# --- a release -------------------------------------------------------------------------------------------------------
def numbers(tag):
    m = re.fullmatch(r"v(\d+)\.(\d+)\.(\d+)", tag)
    return tuple(int(x) for x in m.groups()) if m else None


def next_version(tags, asked="", features=True):
    """The tag of the next release: the one asked for, if it is above all others. Else 0.1.0 for the first; then the second number + 1
    when there is something new to use, the third when there is not."""
    last = max([n for n in map(numbers, tags) if n], default=None)
    if not asked:
        if last is None:
            return "v0.1.0"
        return "v%d.%d.0" % (last[0], last[1] + 1) if features else "v%d.%d.%d" % (last[0], last[1], last[2] + 1)
    tag = "v" + asked.lstrip("v")
    if numbers(tag) is None:
        raise Refused("%s is not a version: 1.2.3" % asked)
    if last and numbers(tag) <= last:
        raise Refused("%s is not above the last one, v%d.%d.%d" % (tag, *last))
    return tag


def refusals(manifest_sha, commit, verdict, unit, on_main, tried, released):
    """Everything that speaks against releasing the test version; nothing known counts as against."""
    state, said = verdict
    out = []
    # (a version's name on a headset, "3-013cf18", does too)
    tried = tried.strip().rsplit("-", 1)[-1].lower()
    if not tried:
        out.append("the field \"tried\" is empty. Type %s there, the test version of now, once somebody has run it on a headset: what GitHub tests "
                   "has no panels, tracking or SteamVR" % commit[:7])
    elif len(tried) < 7 or not commit.startswith(tried):
        out.append("\"tried\" says that %s was run on a headset, but the test version is %s now" % (tried, commit[:7]))
    if not on_main:
        out.append("%s is not on main" % commit[:7])
    if unit != "success":
        out.append("the unit tests of %s: %s" % (commit[:7], unit or "no result yet"))
    if state != "success":
        out.append("the test of the whole system on %s: %s" % (commit[:7], state or "no result yet"))
    elif manifest_sha not in said:
        out.append("the whole system was tested with other files than these")
    if commit in released:
        out.append("%s is released already: %s" % (commit[:7], released[commit]))
    return out


def written(commit="HEAD"):
    """docs/release-notes.md as it was at this commit; nothing if it was not there."""
    r = subprocess.run(["git", "-C", ROOT, "show", "%s:%s" % (commit, NOTES)], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
    return r.stdout.decode("utf-8")


def features(text, fixes=False):
    """The lines of its list, or of the one under "Fixes", each on one line: a release's text keeps the ends of lines on GitHub, unlike a page of the
    repository."""
    out = []
    text, _, fixed = text.partition("\n## Fixes\n")
    for l in (fixed if fixes else text).splitlines():
        if l.startswith("- "):
            out.append(l[2:].strip())
        elif out and l.startswith("  ") and l.strip():
            out[-1] += " " + l.strip()
    return out


# only in the text of the first release of all
FIRST = """**The first public release.** Valve's SteamOS runs directly on the Oculus Quest 1, the way the Steam Frame runs it, with no Android \
underneath.

"""
TEXT = """%(buttons)s%(first)s## What's new

<!-- Yours to write, from here... -->
%(news)s<!-- ...to here. -->
%(pulls)s
## Install

| The headset runs Horizon OS | It runs SteamOS already |
| --- | --- |
| Download the app for your PC, plug the headset in and follow it.<br>**Installing erases the headset**: the app offers a backup first, and can bring Horizon OS back.<br>\
[On a Mac, the first start needs one more step.](%(site)s/blob/main/app/README.md#macos) | Steam's settings, "Check for updates" |

%(people)s---

[Report a problem](%(site)s/issues) · [Discord](https://discord.gg/YsuQsVcck8) · %(built)s

Use it at your own risk. This project is not affiliated with Meta or Valve."""


def text_for(repo, tag, commit, before, news, people, pulls, fixed=()):
    """A release's text. before: the last one's tag, None for the first. news: features()'s lines, which the maintainer goes over on GitHub; fixed: those
    under "Fixes".
    people: who has commits in it. pulls: its pull requests, (number, title, account)."""
    site = "https://github.com/" + repo
    built = "[Built from %s](%s/tree/%s)" % (commit[:7], site, commit)
    if before:
        built = "[Every change since %s](%s/compare/%s...%s) · %s" % (before, site, before, tag, built)
    # (GitHub makes the row of faces "Contributors" below a release's text by itself, from the accounts that the text names with an @)
    by = "**Made by** %s\n\n" % ", ".join("@" + x for x in people) if people else ""
    merged = "\n### Pull requests\n\n%s\n" % "\n".join("- %s by @%s in #%d" % (title, who, n) for n, title, who in pulls) if pulls else ""
    said = "\n".join("- " + n for n in news)
    if fixed:
        said += "%s### Fixes\n\n%s" % (said and "\n\n", "\n".join("- " + n for n in fixed))
    said = said or ("" if pulls else "Fixes and improvements.")
    return TEXT % {"buttons": buttons(repo, tag, APPS), "first": "" if before else FIRST, "site": site, "people": by, "built": built,
                   "news": said and "\n%s\n\n" % said, "pulls": merged}


def buttons(repo, tag, apps):
    """The first lines of a release's text: a download button for each PC app attached to it."""
    out = []
    for name in APPS:
        if name in apps:
            system, colour = APPS[name]
            out.append('<a href="https://github.com/%s/releases/download/%s/%s"><img alt="Download for %s" '
                       'src="https://img.shields.io/badge/Download_for-%s-%s?style=for-the-badge"></a>'
                       % (repo, tag, name, system, system.replace(" ", "_"), colour))
    return '<p align="center">\n%s\n</p>\n\n' % "\n".join(out) if out else ""


def relink(text, repo, tag):
    """The links after the draft's number was changed on GitHub: they hold the one it had."""
    text = re.sub(r"(github\.com/%s/releases/download/)[^/\s)]+/" % re.escape(repo), lambda m: m.group(1) + tag + "/", text)
    return re.sub(r"(github\.com/%s/compare/[^\s)]+?\.\.\.)[^\s)]+" % re.escape(repo), lambda m: m.group(1) + tag, text)


def stable(hub):
    """The releases headsets were offered, the newest first."""
    rel = [r for r in hub.releases() if not r["draft"] and not r["prerelease"] and numbers(r["tag"])]
    return sorted(rel, key=lambda r: numbers(r["tag"]), reverse=True)


def is_on_main(commit):
    return subprocess.run(["git", "-C", ROOT, "merge-base", "--is-ancestor", commit, "origin/main"]).returncode == 0


# what a release is made of: main's when it is made (the same paths as prebuilt.yml's)
MADE_OF = ("src", "kernel", "initrd", "recon/kernel.config", "installer", "device", "tools/build-boot.sh", "tools/build-native.sh",
           "tools/build-encore.sh", "tools/native-deps.txt", "app")


def left_behind(commit):
    """What of a release changed on main since this commit, as folders and files of the repository's first level."""
    return sorted({p.split("/")[0] for p in git("diff", "--name-only", commit, "origin/main", "--", *MADE_OF).splitlines()})


def ready(hub, folder, version="", tried="", on_main=is_on_main, behind=left_behind, notes=written):
    """The test version, fetched into folder, with nothing against it: (its tag, commit, the last release's (tag, commit) or two None,
    what is new, what is fixed)."""
    all_ = hub.releases()
    waiting = [r["tag"] for r in all_ if r["draft"]]
    if waiting:
        raise Refused("there is a draft already, publish it or delete it first: %s" % ", ".join(waiting))
    commit = fetch(hub, TEST, folder)["commit"]
    before, news, fixed, _ = since(hub, notes)
    tag = next_version([r["tag"] for r in all_], version, bool(news))
    why = refusals(sha256(os.path.join(folder, MANIFEST)), commit, hub.verdict(commit), hub.unit_tests(commit), on_main(commit),
                   tried, {before[1]: before[0]})
    if on_main(commit) and behind(commit):
        why.append("a release is what main holds, and main has changed since %s: %s. If no newer test version is on its way, run "
                   "\"prebuilt\" from the Actions tab" % (commit[:7], ", ".join(behind(commit))))
    if why:
        raise Refused("\n".join(why))
    return tag, commit, before, news, fixed


def draft(hub, version="", tried="", apps=(), **kw):
    names = [os.path.basename(a) for a in apps]
    if sorted(names) != sorted(APPS):
        raise Refused("a release has these PC apps: %s; not: %s" % (", ".join(APPS), ", ".join(names) or "none"))
    with tempfile.TemporaryDirectory() as t:
        tag, commit, before, news, fixed = ready(hub, t, version, tried, **kw)
        msha = sha256(os.path.join(t, MANIFEST))
        hub.create(tag, commit, tag, text_for(hub.repo, tag, commit, before[0], news, hub.people(before[1], commit),
                                               hub.pulls(before[1], commit), fixed), "draft")
        try:
            hub.upload(tag, *[os.path.join(t, f) for f in (*FILES, MANIFEST)], *apps)
            with tempfile.TemporaryDirectory() as o:
                fetch(hub, tag, o)
                if sha256(os.path.join(o, MANIFEST)) != msha:
                    raise Refused("the manifest changed on its way")
        except Exception:
            hub.delete(tag)
            raise
    print("%s is ready as a draft, from %s" % (tag, commit[:7]))
    return tag


def accept(hub, tag, login, on_main=is_on_main, text=None):
    """After "Publish release" on GitHub, whoever pressed it and whatever they made: what headsets are offered is a tested
    version, published by a code owner, above the ones before. Anything else is withdrawn."""
    try:
        owner(login, text)
        if numbers(tag) is None:
            raise Refused("%s is not a version: v1.2.3" % tag)
        above = [r["tag"] for r in hub.releases() if r["tag"] != tag and numbers(r["tag"]) and numbers(r["tag"]) > numbers(tag)]
        if above:
            raise Refused("%s is below %s" % (tag, ", ".join(above)))
        with tempfile.TemporaryDirectory() as t:
            commit = fetch(hub, tag, t)["commit"]
            why = refusals(sha256(os.path.join(t, MANIFEST)), commit, hub.verdict(commit), hub.unit_tests(commit), on_main(commit),
                           commit, {})
            if why:
                raise Refused("\n".join(why))
        text = hub.notes(tag)
        hub.edit(tag, "--latest", *(["--notes", relink(text, hub.repo, tag)] if relink(text, hub.repo, tag) != text else []))
    except Exception:
        withdraw(hub, tag)
        raise
    print("%s is what headsets are offered, from %s" % (tag, commit[:7]))


def withdraw(hub, tag):
    """tag is no longer offered. Headsets that have it are offered the one before; its files stay, to look into them."""
    if tag not in [r["tag"] for r in hub.releases() if not r["draft"] and not r["prerelease"]]:
        raise Refused("%s is not a release that headsets are offered" % tag)
    left = [r["tag"] for r in stable(hub) if r["tag"] != tag]
    if left:
        hub.edit(left[0], "--latest")
    hub.edit(tag, "--prerelease", "--latest=false", "--title", tag + WITHDRAWN)
    print("%s is withdrawn; headsets are offered %s" % (tag, left[0] if left else "nothing"))
    return left[0] if left else None


def owners(text):
    """The accounts named in a CODEOWNERS file (its teams are not looked into)."""
    lines = [l.split("#")[0].split() for l in text.splitlines()]
    return {w[1:].lower() for l in lines for w in l[1:] if w.startswith("@") and "/" not in w}


def owner(login, text=None):
    if text is None:
        with open(os.path.join(ROOT, ".github", "CODEOWNERS"), encoding="utf-8") as f:
            text = f.read()
    if not login or login.lower() not in owners(text):
        raise Refused("only a code owner releases or withdraws a version (.github/CODEOWNERS)")


def verify(tag, tries=6, wait=10):
    """From the outside, with the headsets' own code: no token, the public addresses."""
    sys.path.insert(0, os.path.join(ROOT, "installer"))
    import q1net
    import update
    for n in range(tries):
        try:
            man = update.get_manifest(channel="stable")
            if man["release"] != tag:
                raise q1net.Error("headsets are still offered %s" % man["release"])
            with tempfile.TemporaryDirectory() as t:
                for name, f in man["files"].items():
                    os.remove(q1net.fetch(man["base"] + name, os.path.join(t, name), f["sha256"], f["size"]))
            print("headsets are offered %s, %d files, all whole" % (tag, len(man["files"])))
            return
        except (q1net.Error, OSError) as e:
            why = e
            if n + 1 < tries:
                print("%s: again in %d s" % (e, wait), file=sys.stderr)
                time.sleep(wait)
    raise Refused(str(why))


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0], epilog=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("pack")
    p.add_argument("files")
    p.add_argument("out")
    p.add_argument("--commit", default="HEAD")
    p.add_argument("--root", default=ROOT, help="the repository the commit is in")
    sub.add_parser("keep").add_argument("dir")
    p = sub.add_parser("candidate")
    p.add_argument("dir")
    p.add_argument("--app", action="append", default=[], help="a PC app to attach, all of them or none: " + ", ".join(APPS))
    p = sub.add_parser("fetch")
    p.add_argument("tag")
    p.add_argument("dir")
    p = sub.add_parser("mark")
    p.add_argument("state", choices=("success", "failure"))
    p.add_argument("dir")
    p.add_argument("--url", default="")
    for n in ("ready", "draft"):
        p = sub.add_parser(n)
        p.add_argument("--version", default="", help="as 1.2.3 (default: the next one)")
        p.add_argument("--tried", default="", help="the commit someone ran on a headset")
    p.add_argument("--app", action="append", default=[], help="a PC app to attach, all of them: " + ", ".join(APPS))
    p = sub.add_parser("accept")
    p.add_argument("tag")
    p.add_argument("login")
    sub.add_parser("last")
    sub.add_parser("owner").add_argument("login")
    for n in ("withdraw", "verify"):
        sub.add_parser(n).add_argument("tag")
    a = ap.parse_args()
    try:
        if a.cmd == "ready":  # the PC app is built with the number its release will have, from the commit that was tested
            with tempfile.TemporaryDirectory() as t:
                tag, commit, _, _, _ = ready(GitHub(), t, a.version, a.tried)
            print("version=%s\ncommit=%s" % (tag[1:], commit))
            return
        if a.cmd == "pack":
            print(json.dumps(pack(a.files, a.out, a.commit, a.root), indent=1))
        elif a.cmd == "verify":
            verify(a.tag)
        elif a.cmd == "owner":
            owner(a.login)
        elif a.cmd == "last":
            print("".join(r["tag"] for r in stable(GitHub())[:1]))
        elif a.cmd == "keep":
            keep(GitHub(), a.dir)
        elif a.cmd == "candidate":
            candidate(GitHub(), a.dir, a.app)
        elif a.cmd == "fetch":
            print(fetch(GitHub(), a.tag, a.dir, tries=6)["commit"])
        elif a.cmd == "mark":
            GitHub().set_verdict(read_manifest(a.dir)["commit"], a.state,
                                 "manifest " + sha256(os.path.join(a.dir, MANIFEST)), a.url)
        elif a.cmd == "accept":
            accept(GitHub(), a.tag, a.login)
        elif a.cmd == "draft":
            tag = draft(GitHub(), a.version, a.tried, a.app)
            if os.environ.get("GITHUB_OUTPUT"):
                with open(os.environ["GITHUB_OUTPUT"], "a") as f:
                    f.write("tag=%s\n" % tag)
        else:
            withdraw(GitHub(), a.tag)
    except Refused as e:
        for l in str(e).splitlines():
            print("::error::" + l if os.environ.get("GITHUB_ACTIONS") else "refused: " + l, file=sys.stderr)
        sys.exit(1)


if __name__ == "__main__":
    main()
