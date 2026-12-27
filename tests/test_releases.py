"""tools/ci/releases.py: what a push does, what a release needs, and what headsets are offered at every moment. GitHub is a
stand-in in memory; the files, their manifest and the source tree are real."""
import json
import os
import shutil
import subprocess
import sys

import pytest

from conftest import ROOT

sys.path.insert(0, os.path.join(ROOT, "tools", "ci"))
sys.path.insert(0, os.path.join(ROOT, "installer"))
import releases  # noqa: E402
from releases import Refused  # noqa: E402

OWNERS = "# who\n* @Some-Owner  # and why\ndocs/ @org/team\n"


class Hub:
    """GitHub's releases, statuses and runs. die: the name of a call that fails."""

    repo = "o/r"

    def __init__(self):
        self.rel, self.states, self.runs, self.die, self.offered = {}, {}, {}, None, []
        self.merged = {}  # {the same: its pull requests}
        self.who = {}  # {the commit of the release before, or None: who has commits since}

    def _call(self, name):
        if self.die == name:
            raise OSError("gh %s: HTTP 502" % name)

    def releases(self):
        return [dict(tag=t, prerelease=r["kind"] == "prerelease", draft=r["kind"] == "draft", title=r["title"])
                for t, r in reversed(list(self.rel.items()))]

    def latest(self):
        """What releases/latest leads to."""
        full = [t for t, r in self.rel.items() if r["kind"] == "full"]
        marked = [t for t in full if self.rel[t]["latest"]]
        return (marked or full or [None])[-1]

    def download(self, tag, name, folder):
        self._call("download")
        if tag not in self.rel or name not in self.rel[tag]["files"]:
            raise OSError("no asset %s in %s" % (name, tag))
        with open(os.path.join(folder, name), "wb") as f:
            f.write(self.rel[tag]["files"][name])

    def upload(self, tag, *paths):
        for p in paths:
            self._call("upload")
            with open(p, "rb") as f:
                self.rel[tag]["files"][os.path.basename(p)] = f.read()
            if self.die == "second upload":
                self.die = "upload"

    def delete_asset(self, tag, name):
        if self.rel[tag]["files"].pop(name, None) is None:
            raise OSError("no asset")

    def create(self, tag, commit, title, notes, kind):
        assert tag not in self.rel
        self.rel[tag] = dict(kind=kind, title=title, notes=notes, files={}, latest=False, commit=commit)

    def edit(self, tag, *args):
        self._call("edit")
        r = self.rel[tag]
        for i, a in enumerate(args):
            if a == "--title":
                r["title"] = args[i + 1]
            elif a == "--prerelease":
                r["kind"] = "prerelease"
            elif a == "--latest":
                for o in self.rel.values():
                    o["latest"] = False
                r["latest"] = True
            elif a == "--notes":
                r["notes"] = args[i + 1]
            elif a == "--latest=false":
                r["latest"] = False

    def notes(self, tag):
        return self.rel[tag]["notes"]

    def press_publish(self, tag, **edits):
        """The maintainer's click on the releases page, after editing the draft."""
        self.rel[tag].update(edits, kind="full")
        self.edit(tag, "--latest")

    def delete(self, tag):
        del self.rel[tag]

    def verdict(self, commit):
        return self.states.get(commit, (None, ""))

    def unit_tests(self, commit):
        return self.runs.get(commit)

    def people(self, before, commit):
        return self.who.get(before, [])

    def pulls(self, before, commit):
        return self.merged.get(before, [])


def git(d, *a):
    return subprocess.run(["git", "-c", "user.name=t", "-c", "user.email=t@example.com", *a], cwd=str(d), check=True,
                          capture_output=True, text=True).stdout.strip()


@pytest.fixture
def w(tmp_path):
    class World:
        hub, repo, tmp = Hub(), tmp_path / "repo", tmp_path
        page, pages = "# What each release brings\n\nA line each.\n\n", {}

        def push(self, n, tested=True, unit="success", feature="", fix=""):
            """A push that changes what headsets get, up to full-image.yml's verdict. feature: its line in docs/release-notes.md."""
            top, _, low = self.page.partition("\n## Fixes\n\n")
            top, low = top + (feature and "- %s\n" % feature), low + (fix and "- %s\n" % fix)
            self.page = top + (low and "\n## Fixes\n\n" + low)
            (self.repo / "device").mkdir(parents=True, exist_ok=True)
            (self.repo / "device" / "x.sh").write_bytes(b"echo %d\n" % n)
            git(self.repo, "add", ".")
            git(self.repo, "commit", "-qm", "change %s" % n)
            files, out = tmp_path / ("files%s" % n), tmp_path / ("packed%s" % n)
            files.mkdir()
            for f in releases.BINARIES:
                (files / f).write_bytes(("%s of %s" % (f, n)).encode())
            man = releases.pack(str(files), str(out), "HEAD", str(self.repo))
            releases.candidate(self.hub, str(out))
            self.hub.runs[man["commit"]] = unit
            self.pages[man["commit"]] = self.page
            if tested is not None:
                self.hub.states[man["commit"]] = ("success" if tested else "failure",
                                                  "manifest " + releases.sha256(str(out / "manifest.json")))
            return man["commit"]

        def apps(self):
            for a in releases.APPS:
                (tmp_path / a).write_bytes(a.encode())
            return [str(tmp_path / a) for a in sorted(releases.APPS)]

        def draft(self, version="", tried=None, on_main=True, behind=(), apps=None):
            """tried: by default the test version of the moment."""
            if tried is None:
                tried = json.loads(self.hub.rel["test"]["files"].get("manifest.json", b'{"commit": ""}'))["commit"][:7]
            return releases.draft(self.hub, version, tried, self.apps() if apps is None else apps, on_main=lambda c: on_main,
                                  behind=lambda c: list(behind), notes=lambda c=None: self.pages[c] if c else self.page)

        def accept(self, tag, who="some-owner"):
            return releases.accept(self.hub, tag, who, on_main=lambda c: True, text=OWNERS)

        def release(self, n):
            c = self.push(n)
            tag = self.draft()
            self.hub.press_publish(tag)
            self.accept(tag)
            return tag, c
    git(tmp_path, "init", "-q", str(tmp_path / "repo"))
    git(tmp_path / "repo", "config", "core.autocrlf", "false")
    World.pages = {}
    return World()


def test_a_push_never_reaches_a_headset(w):
    w.push(1)
    assert w.hub.latest() is None
    tag, commit = w.release(2)
    for n, how in ((3, {}), (4, dict(tested=False)), (5, dict(unit="failure"))):
        w.push(n, **how)
        assert w.hub.latest() == tag
        assert json.loads(w.hub.rel[tag]["files"]["manifest.json"])["commit"] == commit
    assert [t for t in w.hub.rel] == ["test", tag]  # one test version, always the same entry


def test_the_test_version_holds_the_commits_sources(w, tmp_path):
    import zipfile
    c = w.push(1)
    man = releases.fetch(w.hub, "test", str(tmp_path / "got"))
    assert man["commit"] == c and set(man["files"]) == set(releases.FILES)
    with zipfile.ZipFile(str(tmp_path / "got" / "tree.zip")) as z:
        assert z.read("repo/device/x.sh") == b"echo 1\n"


def test_the_test_versions_text_says_what_is_new_since_the_release(w):
    w.push(1, feature="Out already", fix="Fixed already")
    w.hub.press_publish(w.draft())
    w.push(2, feature="A new thing", fix="A sound that was gone")
    packed = str(w.tmp / "packed2")
    text = lambda notes: releases.candidate(w.hub, packed, notes=notes) or w.hub.rel["test"]["notes"]  # noqa: E731
    got = text(lambda c=None: w.pages[c] if c else w.page)
    assert "## Since v0.1.0\n\n- A new thing\n\n## Fixed since v0.1.0\n\n- A sound that was gone\n\nBuilt from " in got and "already" not in got
    # the last release's page is not in this clone: no list, rather than the whole page
    got = text(lambda c=None: "" if c else w.page)
    assert "- " not in got and "Built from " in got

    def broken(c=None):
        raise OSError("no git")
    assert "Built from " in text(broken)


def test_headsets_do_not_download_what_only_a_pc_uses():
    """The website came with 9 MB more for each installation and update (2026-12-23)."""
    if not os.path.exists(os.path.join(ROOT, ".git")):
        pytest.skip("not a git checkout")
    out = subprocess.run(["git", "ls-files", "--", ".", *releases.NOT_FOR_HEADSETS], cwd=releases.ROOT, capture_output=True,
                         text=True, check=True).stdout.split("\n")
    assert "device/install-image.sh" in out and "installer/update.py" in out
    assert not [f for f in out if f.startswith(("site/", "app/", "docs/app-mockup/"))]


def test_a_draft_is_offered_to_nobody_and_can_be_edited(w):
    c = w.push(1)
    tag = w.draft()
    r = w.hub.rel[tag]
    assert (tag, r["kind"], r["commit"]) == ("v0.1.0", "draft", c) and w.hub.latest() is None
    # the very files that were tested, and the PC apps
    assert r["files"] == {**w.hub.rel["test"]["files"], **{a: a.encode() for a in releases.APPS}}
    w.push(2)  # the draft keeps its own
    w.hub.press_publish(tag, title="First!", notes="what I wrote")
    w.accept(tag)
    assert w.hub.latest() == tag and w.hub.rel[tag]["notes"] == "what I wrote"
    assert json.loads(w.hub.rel[tag]["files"]["manifest.json"])["commit"] == c


@pytest.mark.parametrize("push, draft, why", [
    (dict(tested=None), {}, "the whole system on .*no result yet"),
    (dict(tested=False), {}, "the whole system on .*failure"),
    (dict(unit="failure"), {}, "unit tests of .*failure"),
    (dict(unit=None), {}, "unit tests of .*no result yet"),
    ({}, dict(tried=""), 'the field "tried" is empty. Type [0-9a-f]{7} there'),
    ({}, dict(tried="2-0000000"), "0000000 was run on a headset, but the test version is"),
    ({}, dict(tried="0"), "0 was run on a headset"),
    ({}, dict(behind=["app", "src"]), "main has changed since .*: app, src"),
    ({}, dict(apps=[]), "has these PC apps"),
    ({}, dict(on_main=False), "not on main"),
    ({}, dict(version="1.0"), "not a version"),
])
def test_no_draft_without_every_check(w, push, draft, why):
    w.push(1, **push)
    with pytest.raises(Refused, match=why):
        w.draft(**draft)
    assert list(w.hub.rel) == ["test"]


def test_a_verdict_is_for_the_files_that_were_tested(w):
    c = w.push(1)
    out = w.tmp / "again"
    files = w.tmp / "files1"
    (files / "installer.img").write_bytes(b"built again, a little different")
    releases.pack(str(files), str(out), c, str(w.repo))
    releases.candidate(w.hub, str(out))
    with pytest.raises(Refused, match="other files than these"):
        w.draft()


def test_versions_go_up(w):
    tags = ["test", "v0.0.9", "v0.0.10", "x"]
    assert releases.next_version(tags, features=False) == "v0.0.11" and releases.next_version(tags) == "v0.1.0"
    assert releases.next_version(["test"]) == releases.next_version([], features=False) == "v0.1.0"
    assert releases.next_version(["v0.0.9"], "1.2.3") == releases.next_version(["v0.0.9"], "v1.2.3") == "v1.2.3"
    with pytest.raises(Refused, match="not above"):
        releases.next_version(["v0.2.0"], "0.1.9")
    tag, _ = w.release(1)
    with pytest.raises(Refused, match="released already: v0.1.0"):
        w.draft()
    w.push(2)
    assert w.draft("0.3.0") == "v0.3.0"
    w.push(3)
    with pytest.raises(Refused, match="a draft already.*v0.3.0"):
        w.draft()


def test_what_was_run_on_a_headset_is_what_is_released(w):
    """Its name there, "2-" and the commit's start, does; a push after it does not go out in its place."""
    c = w.push(1)
    later = w.push(2)
    with pytest.raises(Refused, match="%s was run on a headset, but the test version is %s now" % (c[:7], later[:7])):
        w.draft(tried=c[:7])
    assert w.hub.rel[w.draft(tried="2-" + later[:7])]["commit"] == later


def test_what_a_release_is_made_of(tmp_path):
    """The paths whose push makes a new test version: a release never lacks what main has of them."""
    with open(os.path.join(ROOT, ".github", "workflows", "prebuilt.yml"), encoding="utf-8") as f:
        paths = f.read().split("paths:")[1].split("concurrency")[0].split("# the same builds")[0]
    listed = {l.split("'")[1].removesuffix("/**") for l in paths.splitlines() if l.strip().startswith("- '")}
    ours = {"tools/ci/releases.py", "tools/ci/prebuilt_plan.py", ".github/workflows/prebuilt.yml", "tools/ci/app-tools.sh"}
    assert ours < listed and listed - ours == set(releases.MADE_OF)


def test_the_text_of_a_release(w):
    """Nothing to write before the button is pressed: the first release alone says that it is, each has the lines that came since the
    one before, in the maintainer's own part, then its pull requests, and the accounts whose commits it holds."""
    w.hub.who[None], w.hub.merged[None] = ["ann", "bob"], [(4, "fix: 100 % less", "bob"), (7, "feat: b", "ann")]
    w.push(1, feature="**Hands**")
    first = w.release(2)
    text = w.hub.rel[first[0]]["notes"]
    assert first[0] == "v0.1.0" and "first public release" in text and "\n\n- **Hands**\n\n<!-- ...to here" in text
    assert "\n### Pull requests\n\n- fix: 100 % less by @bob in #4\n- feat: b by @ann in #7\n\n## Install" in text
    assert text.index("## What's new") < text.index("Yours to write") < text.index("Hands") < text.index("Pull requests") < text.index("## Install")
    assert "**Made by** @ann, @bob\n" in text and "Installing erases the headset" in text and "compare" not in text and "%(" not in text

    w.hub.who[first[1]] = ["cat"]
    w.push(3, feature="**Sleep**")
    second = w.release(4)
    text = w.hub.rel[second[0]]["notes"]
    assert second[0] == "v0.2.0" and "first public release" not in text and "\n\n- **Sleep**\n\n" in text and "Hands" not in text
    assert "**Made by** @cat\n" in text and "ann" not in text and "https://github.com/o/r/compare/v0.1.0...v0.2.0" in text

    tag, _ = w.release(5)  # no new feature, nobody known to GitHub
    text = w.hub.rel[tag]["notes"]
    assert tag == "v0.2.1" and "\n\nFixes and improvements.\n\n" in text and "Made by" not in text and "Sleep" not in text
    assert "Pull requests" not in text

    w.push(6, fix="No freeze")  # fixes alone: the third number
    tag, _ = w.release(7)
    text = w.hub.rel[tag]["notes"]
    assert tag == "v0.2.2" and "\n\n### Fixes\n\n- No freeze\n\n<!-- ...to here" in text and "Fixes and improvements" not in text
    w.push(8, feature="**A desktop**", fix="No flash")
    tag, _ = w.release(9)
    text = w.hub.rel[tag]["notes"]
    assert tag == "v0.3.0" and "\n\n- **A desktop**\n\n### Fixes\n\n- No flash\n\n<!--" in text and "No freeze" not in text


def test_the_page_of_features():
    assert releases.features("# Title\n\nwhat it is\n  for\n\n- a\n  b\n- c\n\nafter\n") == ["a b", "c"]
    with open(os.path.join(ROOT, releases.NOTES), encoding="utf-8") as f:
        lines = releases.features(f.read())
        f.seek(0)
        fixed = releases.features(f.read(), fixes=True)
    assert lines and fixed and len(set(lines + fixed)) == len(lines + fixed)
    assert releases.features("- a\n\n## Fixes\n\n- b\n") == ["a"] and releases.features("- a\n\n## Fixes\n\n- b\n", fixes=True) == ["b"]


def test_the_pull_requests_of_a_release(monkeypatch):
    """Those whose merge it holds, wherever they were merged; never another's."""
    hub, asked = releases.GitHub("o/r"), []
    monkeypatch.setattr(releases, "git", lambda *a: asked.append(a) or "m1\nm3")
    monkeypatch.setattr(hub, "gh", lambda *a: '["2026-12-03","m3",9,"c","ann"]\n["2026-12-02","m2",8,"b","ann"]\n["2026-12-01","m1",7,"a","bob"]\n')
    assert hub.pulls("old", "new") == hub.pulls(None, "new") == [(7, "a", "bob"), (9, "c", "ann")]
    assert asked == [("rev-list", "^old", "new"), ("rev-list", "new")]


def test_who_has_commits_in_a_release(monkeypatch):
    """Who has the most first, each once; before the first release, everybody."""
    hub, asked = releases.GitHub("o/r"), []
    monkeypatch.setattr(hub, "gh", lambda *a: asked.append(a) or "bob\nann\nann\n")
    assert hub.people(None, "c1") == hub.people("c1", "c2") == ["ann", "bob"]
    assert [a[2] for a in asked] == ["repos/o/r/commits?sha=c1&per_page=100", "repos/o/r/compare/c1...c2?per_page=100"]
    assert all("--paginate" in a and '"User"' in a[-1] for a in asked)


def test_the_apps_are_the_first_thing_on_the_page(w):
    w.push(1)
    tag = w.draft()
    first, rest = w.hub.rel[tag]["notes"].split("</p>", 1)
    base = "https://github.com/o/r/releases/download/v0.1.0/"
    at = [first.index(x) for a, (system, _) in releases.APPS.items() for x in (base + a, 'alt="Download for %s"' % system)]
    assert at == sorted(at) and "compare" not in rest and set(releases.APPS) < set(w.hub.rel[tag]["files"])
    assert "for-Linux_GUI-" in first and "for-Linux_CLI-" in first
    # its number changed in GitHub's editor, and some text of the maintainer's: the buttons lead to the files all the same
    r = w.hub.rel.pop(tag)
    w.hub.rel["v1.0.0"] = r
    w.hub.press_publish("v1.0.0", notes=r["notes"] + " https://github.com/x/y/releases/download/v3/z https://github.com/o/r/compare/v0.0.0...v0.1.0")
    w.accept("v1.0.0")
    text = w.hub.rel["v1.0.0"]["notes"]
    assert text.count("o/r/releases/download/v1.0.0/") == len(releases.APPS) and "v0.1.0" not in text
    assert "x/y/releases/download/v3/z" in text and text.endswith("o/r/compare/v0.0.0...v1.0.0")
    w.push(2)
    with pytest.raises(Refused, match="not: setup.exe"):
        w.draft(apps=["setup.exe"])


def test_each_app_is_built_attached_and_looked_for_under_one_name():
    def read(*p):
        with open(os.path.join(os.path.dirname(__file__), "..", *p), encoding="utf-8") as f:
            return f.read()

    build, web = read("app", "build.sh"), read("app", "src", "engine", "web.rs")
    flows = [read(".github", "workflows", f) for f in ("release.yml", "prebuilt.yml")]
    for name in releases.APPS:
        assert name in build and '"%s"' % name in web, name
        assert all("app/%s\n" % name in f for f in flows), name


def test_the_test_version_has_the_apps_of_its_last_change(w):
    packed = str(w.tmp / "packed1")
    w.push(1)
    releases.candidate(w.hub, packed, w.apps())
    files = w.hub.rel["test"]["files"]
    assert set(files) == {*releases.FILES, "manifest.json", *releases.APPS}
    assert not set(releases.APPS) & set(json.loads(files["manifest.json"])["files"])  # no headset downloads them
    before = {a: files[a] for a in releases.APPS}
    w.push(2)  # nothing of the app changed: none is built
    assert {a: w.hub.rel["test"]["files"][a] for a in releases.APPS} == before
    with pytest.raises(Refused, match="not: q1steamos"):  # one alone would stand beside older ones
        releases.candidate(w.hub, packed, [str(w.tmp / "q1steamos")])


def test_an_upload_that_fails_leaves_no_draft(w):
    w.push(1)
    for die in ("upload", "second upload"):
        w.hub.die = die
        with pytest.raises(OSError):
            w.draft()
        assert list(w.hub.rel) == ["test"]
    w.hub.die = None
    assert w.draft() == "v0.1.0"


def test_a_push_that_stops_half_way_leaves_no_wrong_test_version(w):
    """Its files without their manifest: nothing to install, nothing to keep binaries from; the next push repairs it."""
    w.push(1)
    w.hub.die = "second upload"
    with pytest.raises(OSError):
        w.push(2)
    assert "manifest.json" not in w.hub.rel["test"]["files"]
    w.hub.die = None
    with pytest.raises(OSError):
        w.draft()
    c = w.push(3)
    assert releases.fetch(w.hub, "test", str(w.tmp / "t"))["commit"] == c


def test_what_someone_else_publishes_is_withdrawn(w):
    good, _ = w.release(1)
    w.push(2)
    tag = w.draft()
    w.hub.press_publish(tag)
    with pytest.raises(Refused, match="code owner"):
        w.accept(tag, "a-contributor")
    assert w.hub.latest() == good and w.hub.rel[tag]["title"].endswith("(withdrawn)")


@pytest.mark.parametrize("name, spoil, why", [
    ("v0.1.1", lambda f: f.update({"installer.img": b"something else"}), "installer.img is not the file"),
    ("v0.1.1", lambda f: f.update({"manifest.json": f["manifest.json"].replace(b"{", b"{ ", 1)}), "other files than these"),
    ("v0.1.1", lambda f: f.clear(), "no asset"),
    ("latest-and-greatest", lambda f: None, "not a version"),
    ("v0.0.0", lambda f: None, "is below v0.1.0"),
])
def test_a_release_made_by_hand_is_checked_too(w, name, spoil, why):
    good, _ = w.release(1)
    w.push(2)
    w.hub.create(name, "x", name, "", "draft")
    w.hub.rel[name]["files"] = dict(w.hub.rel["test"]["files"])
    spoil(w.hub.rel[name]["files"])
    w.hub.press_publish(name)
    with pytest.raises((Refused, OSError), match=why):
        w.accept(name)
    assert w.hub.latest() == good


def test_withdraw(w):
    a, _ = w.release(1)
    b, _ = w.release(2)
    assert w.hub.latest() == b
    assert releases.withdraw(w.hub, b) == a and w.hub.latest() == a
    with pytest.raises(Refused):
        releases.withdraw(w.hub, b)
    with pytest.raises(Refused):
        releases.withdraw(w.hub, "test")
    w.push(3)
    assert w.draft() == "v0.1.2"  # a withdrawn number is not used again
    assert releases.withdraw(w.hub, a) is None and w.hub.latest() is None


def test_the_test_version_turned_into_a_release_is_withdrawn(w):
    good, _ = w.release(1)
    w.push(2)
    w.hub.press_publish("test")
    assert w.hub.latest() == "test"
    with pytest.raises(Refused, match="not a version"):
        w.accept("test")
    assert w.hub.latest() == good
    w.push(3)
    assert w.hub.latest() == good and w.hub.rel["test"]["title"].startswith("Test version")


def test_owners():
    assert releases.owners(OWNERS) == {"some-owner"}
    releases.owner("Some-Owner", OWNERS)
    for who in ("", "team", "and", "someone"):
        with pytest.raises(Refused):
            releases.owner(who, OWNERS)
    releases.owner("nicolas-riera")  # the repository's own file


def test_a_test_version_that_is_being_replaced_is_asked_for_again(w):
    """The files of a push take the place of the last one's while another run reads them (2026-12-26: "no assets match")."""
    w.push(1)
    files, asked = w.hub.rel["test"]["files"], []
    old, plain = files["installer.img"], w.hub.download

    def download(tag, name, folder):
        asked.append(name)
        if name == "installer.img":  # gone, then the new one beside the old manifest, then whole
            n = asked.count(name)
            files.pop(name, None)
            if n > 1:
                files[name] = b"of the next push" if n == 2 else old
        plain(tag, name, folder)

    w.hub.download = download
    assert releases.fetch(w.hub, "test", str(w.tmp / "f"), tries=3, wait=0) == releases.read_manifest(str(w.tmp / "f"))
    assert asked.count("installer.img") == 3
    asked.clear()
    with pytest.raises(OSError):  # and not for ever
        releases.fetch(w.hub, "test", str(w.tmp / "f"), tries=1, wait=0)


def test_keep_takes_back_what_was_not_built(w):
    w.push(1)
    d = w.tmp / "next"
    d.mkdir()
    (d / "installer.img").write_bytes(b"built again")
    releases.keep(w.hub, str(d))
    assert (d / "installer.img").read_bytes() == b"built again"
    assert (d / "native-arm64.tar.zst").read_bytes() == b"native-arm64.tar.zst of 1"
    w.hub.rel["test"]["files"]["boot-native-holo.img"] = b"damaged"
    os.remove(str(d / "boot-native-holo.img"))
    with pytest.raises(Refused, match="boot-native-holo.img"):
        releases.keep(w.hub, str(d))


# --- the headset's side ----------------------------------------------------------------------------------------------
@pytest.mark.skipif(sys.platform == "win32", reason="installer/update.py is Linux only")
def test_which_version_a_headset_asks_for(tmp_path, monkeypatch, capsys):
    import types

    import update
    conf, seen = tmp_path / "update.conf", []
    monkeypatch.setattr(update, "CONF", str(conf))
    here = "https://github.com/nicolas-riera/Quest1-SteamOS/releases/"
    where = [here + "tag/v1.2.3"]
    monkeypatch.setattr(update, "landed", lambda u: seen.append(u) or where[0])
    assert update.where() == (here + "download/v1.2.3/", "v1.2.3") and seen == [here + "latest"]
    assert update.where(channel="test") == (here + "download/test/", "test")
    assert update.where(base="http://x/y") == ("http://x/y/", None)
    conf.write_text("# a comment=1\nchannel = test\n")
    assert update.where()[1] == "test" and update.where(channel="stable")[1] == "v1.2.3"
    conf.write_text("base=http://10.0.0.1/z/\n")
    assert update.where() == ("http://10.0.0.1/z/", None)
    # Steam's word for the releases once its own client is on a beta: "beta" alone is not one of quest1-update's (#174)
    conf.write_text("channel=beta\n")
    update.channel(types.SimpleNamespace(value=None))
    assert update.where()[1] == "v1.2.3" and capsys.readouterr().out.startswith("stable (")
    conf.write_text("channel=nightly\n")
    with pytest.raises(update.Error, match="nightly"):
        update.where()
    conf.unlink()
    where[0] = here[:-1]  # GitHub's answer when nothing was released
    with pytest.raises(update.Error, match="no version has been released"):
        update.where()


@pytest.mark.skipif(sys.platform == "win32", reason="installer/update.py is Linux only")
@pytest.mark.parametrize("answer", ["<html>Sign in to the Wi-Fi</html>", "", "[]", "null", '{"commit": "x"}'])
def test_what_is_no_manifest_is_said(monkeypatch, answer):
    """A network with a page of its own answers with it: an Error, that the app and Steam show, not a traceback."""
    import update
    monkeypatch.setattr(update, "read_url", lambda u: answer)
    with pytest.raises(update.Error, match="is not one this installer can use"):
        update.get_manifest(base="http://x/y")


@pytest.mark.skipif(sys.platform == "win32", reason="a POSIX shell")
def test_a_made_up_next_version(tmp_path):
    if not shutil.which("git") or subprocess.run(["git", "-C", ROOT, "rev-parse"], capture_output=True).returncode:
        pytest.skip("not a git checkout")
    p = tmp_path / "packed"
    p.mkdir()
    for f in releases.BINARIES:
        (p / f).write_bytes(b"ANDROID!".ljust(64, b"\1") + b"console=x".ljust(512, b"\0") + b"rest")
    r = subprocess.run(["sh", os.path.join(ROOT, "tools/ci/next_version.sh"), str(p), str(tmp_path / "next")],
                       capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    man = releases.check(str(tmp_path / "next"))
    assert man["commit"] == r.stdout.strip()
    boot = (tmp_path / "next" / "boot-native-holo.img").read_bytes()
    assert boot[64:80].rstrip(b"\0") == b"console=x q1ci=1" and boot[576:] == b"rest"
