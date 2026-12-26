"""The saves of Encore's games, there and back (docs/quest-games.md, "The saves of the games"): what is a save, the headset's side of the
PC app (device/quest1-saves.py), and how a game takes them at its start (src/questgames/files/src/encore/saves.h). The app's own side is
app/src/engine/saves.rs, checked by cargo test on the same list, tests/saves_cases.json."""
import importlib.util
import io
import json
import os
import subprocess
import sys
import tarfile
from pathlib import Path

import pytest

from conftest import ROOT

spec = importlib.util.spec_from_file_location("quest1_saves", os.path.join(ROOT, "device/quest1-saves.py"))
qs = importlib.util.module_from_spec(spec)
spec.loader.exec_module(qs)
CASES = json.loads(Path(ROOT, "tests/saves_cases.json").read_text(encoding="utf-8"))
GAME = "com.example.game"
posix = pytest.mark.skipif(sys.platform == "win32", reason="links, the headset's own side")


def test_what_a_save_is():
    for path, size in CASES["taken"]:
        assert qs.safe(path) and qs.wanted(path, size), path
    for path, size in CASES["left"]:
        assert qs.safe(path) and not qs.wanted(path, size), path
    assert not [p for p in CASES["never"] if qs.safe(p)]
    assert all(map(qs.package, CASES["packages"])) and not [p for p in CASES["no_packages"] if qs.package(p)]


def tar(*members):
    out = io.BytesIO()
    with tarfile.open(fileobj=out, mode="w", format=tarfile.GNU_FORMAT) as t:
        for name, data, *kind in members:
            m = tarfile.TarInfo(name)
            m.size, m.mtime, m.mode = len(data), 1766580000, 0o777
            if kind:
                m.type, m.linkname, m.size = kind[0], "/etc/passwd", 0
            t.addfile(m, io.BytesIO(data))
    return io.BytesIO(out.getvalue())


def write(top, files):
    for name, data in files.items():
        p = Path(top, name)
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(data)


def tree(at):
    return {str(p.relative_to(at)).replace(os.sep, "/"): p.read_bytes() for p in Path(at).rglob("*") if p.is_file() and not p.is_symlink()}


@posix
def test_only_saves_come_in(tmp_path):
    top = str(tmp_path)
    assert qs.put(top, tar((GAME + "/data/files/a b.sav", b"1"), (GAME + "/private/shared_prefs/x.xml", b"2"))) == {"games": 1}
    a = tmp_path / "saves" / GAME / "data/files/a b.sav"
    assert a.read_bytes() == b"1" and a.stat().st_mtime == 1766580000 and a.stat().st_mode & 0o777 == 0o600
    before = tree(tmp_path)
    for bad in [("../x", b""), (GAME + "/data/../../x", b""), ("/etc/x", b""), (GAME + "/data/files/a.so", b"x"), (GAME + "/data/files/a", b"\x7fELF"),
                (GAME + "/etc/a", b"x"), (GAME + "/private/volumes/a", b"x"), (GAME + "/private/files", b"x"), ("com.oculus.x/data/files/a", b"x"),
                (GAME + "/data/files/l", b"", tarfile.SYMTYPE), (GAME + "/data/files/l", b"", tarfile.LNKTYPE), (GAME + "/data/files", b"", tarfile.DIRTYPE)]:
        # (also behind one that is right: nothing of a wrong file stays)
        with pytest.raises((ValueError, tarfile.TarError)):
            qs.put(top, tar(("com.example.other/data/files/ok", b"ok"), bad))
        assert tree(tmp_path) == before and not (tmp_path / "saves.new").exists(), bad
    # cut in the middle
    whole = tar((GAME + "/data/files/a", b"x" * 5000)).getvalue()
    with pytest.raises((tarfile.TarError, OSError, ValueError)):
        qs.put(top, io.BytesIO(whole[:3000]))
    assert tree(tmp_path) == before


@posix
def test_waiting_ones_are_replaced_and_kept(tmp_path):
    for i in range(4):
        qs.put(str(tmp_path), tar((GAME + "/data/files/a", b"%d" % i)))
    assert tree(tmp_path / "saves") == {GAME + "/data/files/a": b"3"}
    assert sorted(tree(tmp_path / "saves-kept").values()) == [b"1", b"2"]


@posix
def test_what_encore_has(tmp_path, capsys):
    users = "data/data/users/"
    write(tmp_path, {
        users + "k1/" + GAME + "/external-data/files/old": b"old",
        users + "k2/" + GAME + "/external-data/files/Slot/été.sav": b"new",
        users + "k2/" + GAME + "/external-data/files/il2cpp/Metadata/x": b"made again",
        users + "k2/" + GAME + "/shared_prefs/p.xml": b"<map/>",
        users + "k2/" + GAME + "/cache/x": b"no",
        users + "k2/" + GAME + "/volumes/data/x": b"the engine's",
        users + "k2/" + GAME + "/external/" + GAME + "/progress": b"shared",
        users + "k2/" + GAME + "/external/Movies/x": b"nobody's",
        users + "k2/com.example.pinned@12/external-data/files/x": b"x",
        users + "k2/com.oculus.thing/external-data/files/x": b"Meta's",
        "saves/com.example.waiting/data/files/w": b"not taken yet",
    })
    os.utime(tmp_path / (users + "k1/" + GAME + "/external-data/files/old"), (1000, 1000))
    (tmp_path / (users + "k2/" + GAME + "/external-data/files/link")).symlink_to("/etc/passwd")
    all_ = qs.games(str(tmp_path))
    assert [(g["package"], g["files"], g["private"]) for g in qs.told(all_)["games"]] == [(GAME, 3, True), ("com.example.waiting", 1, False)]
    out = io.BytesIO()
    qs.get(all_, out)
    out.seek(0)
    with tarfile.open(fileobj=out) as t:
        names = {m.name: t.extractfile(m).read() for m in t}
    assert names == {GAME + "/data/files/Slot/été.sav": b"new", GAME + "/shared/progress": b"shared", GAME + "/private/shared_prefs/p.xml": b"<map/>",
                     "com.example.waiting/data/files/w": b"not taken yet"}
    # and in again, on another headset
    out.seek(0)
    assert qs.put(str(tmp_path / "other"), out) == {"games": 2} if (tmp_path / "other").mkdir() is None else None


@posix
def test_a_file_that_goes_away_meanwhile_costs_only_itself(tmp_path):
    """A game that runs replaces its temporary files: the tar of every game ended there."""
    at = "data/data/users/k1/" + GAME + "/external-data/files/"
    write(tmp_path, {at + "a.tmp": b"a", at + "b.sav": b"b", at + "c.sav": b"c", at + "d.sav": b"d"})
    all_ = qs.games(str(tmp_path))
    (tmp_path / (at + "a.tmp")).unlink()
    (tmp_path / (at + "c.sav")).unlink()
    (tmp_path / (at + "c.sav")).symlink_to("/etc/passwd")
    out = io.BytesIO()
    qs.get(all_, out)
    out.seek(0)
    with tarfile.open(fileobj=out) as t:
        assert {m.name: t.extractfile(m).read() for m in t} == {GAME + "/data/files/b.sav": b"b", GAME + "/data/files/d.sav": b"d"}


@posix
def test_a_file_that_goes_away_while_they_are_listed(tmp_path, monkeypatch):
    at = "data/data/users/k1/" + GAME + "/external-data/files/"
    write(tmp_path, {at + "a.tmp": b"a", at + "b.sav": b"b"})
    real = os.lstat

    def lstat(p, **kw):
        if str(p).endswith("a.tmp"):
            raise FileNotFoundError(p)
        return real(p, **kw)
    monkeypatch.setattr(qs.os, "lstat", lstat)
    assert [f[0] for f in qs.games(str(tmp_path))[GAME][0]] == ["data/files/b.sav"]


HARNESS = r"""
#include "encore/saves.h"
#include <iostream>
int main(int, char** a) { std::cout << encore::saves::take(a[1], a[2], a[3]) << encore::saves::copy_of(a[4], a[3]); }
"""


@posix
def test_a_game_takes_its_saves_at_its_start(tmp_path, build_native):
    exe = build_native(HARNESS, flags=["-std=c++20", "-I" + str(Path(ROOT, "src/questgames/files/src"))])
    top, root = tmp_path / "encore", tmp_path / "encore/data/data/users/k/" / GAME

    def start(name="x"):
        return subprocess.run([exe, top, root, GAME, name], check=True, capture_output=True, text=True).stdout

    top.mkdir()
    assert start() == "00"
    # the first start ever
    members = (GAME + "/data/files/a", b"1"), (GAME + "/shared/s", b"2"), (GAME + "/private/shared_prefs/p", b"3")
    qs.put(str(top), tar(*members, ("com.example.other/data/files/o", b"4")))
    assert start() == "10"
    assert tree(root) == {"external-data/files/a": b"1", "external/" + GAME + "/s": b"2", "shared_prefs/p": b"3"}
    assert tree(top / "saves") == {"com.example.other/data/files/o": b"4"} and not (top / "saves-kept").exists()
    assert start() == "00"
    # later ones: what the game has is kept, what the saves do not speak of stays
    for i in range(3):
        write(root, {"external-data/files/a": b"played %d" % i, "external-data/files/b": b"b", "databases/d": b"d"})
        qs.put(str(top), tar((GAME + "/data/files/a", b"again")))
        assert start() == "10"
        assert tree(root) == {"external-data/files/a": b"again", "external/" + GAME + "/s": b"2", "shared_prefs/p": b"3", "databases/d": b"d"}
    kept = tree(top / "saves-kept")
    assert sorted(v for k, v in kept.items() if k.endswith("/a")) == [b"played 1", b"played 2"] and len(kept) == 4
    # a folder that the engine made and that holds nothing is no save
    (root / "external-data/files/a").unlink()
    qs.put(str(top), tar((GAME + "/data/files/a", b"x")))
    assert start() == "10" and len(tree(top / "saves-kept")) == 4
    for name, yes in [(GAME + "-20261224-150200", 1), (GAME + "-20261224-150200-1", 1), (GAME + "2-20261224-150200", 0), (GAME + "-x", 0), (GAME, 0)]:
        assert start(name)[1] == str(yes), name


def test_the_two_sides_name_the_same_places():
    header = Path(ROOT, "src/questgames/files/src/encore/saves.h").read_text(encoding="utf-8")
    assert "{%s}" % ", ".join('"%s"' % n for n in qs.PRIVATE) in header
    cli = Path(ROOT, "src/questgames/files/src/encore/cli.cpp").read_text(encoding="utf-8")
    # never before the account's right to the game is known, nor while it runs
    play = cli[cli.index("int play("):]
    owned, alone, taken = (play.index(x) for x in ("does not own this game", "const auto lock = only_start(", "saves::take("))
    assert max(owned, alone) < taken < play.index("process.spawn(")
    assert "std::make_unique<FileLock>(file, false)" in cli[cli.index("only_start(const"):cli.index("int play(")]
    assert "quest1-saves.py" in Path(ROOT, "device/holo-pc-access.sh").read_text(encoding="utf-8")
