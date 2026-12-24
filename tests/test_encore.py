"""Encore (src/encore) and its engine (src/questgames), docs/quest-games.md: the engine's download and assembly against a made-up
release, the sign-in address's way back, the words, the refusals, and that the folder of the engine still says what it is made of."""
import hashlib
import importlib.util
import io
import json
import os
import re
import subprocess
import sys
import tarfile
import threading
from pathlib import Path

import pytest

from conftest import ROOT

ENCORE = Path(ROOT, "src/encore")
GAMES = Path(ROOT, "src/questgames")
posix = pytest.mark.skipif(sys.platform != "linux", reason="unix sockets, hard links")


@pytest.fixture
def setup(tmp_path, monkeypatch):
    monkeypatch.setenv("XDG_DATA_HOME", str(tmp_path / "data"))
    monkeypatch.setenv("XDG_RUNTIME_DIR", str(tmp_path))
    monkeypatch.setenv("ENCORE_LIB", str(tmp_path / "lib"))
    spec = importlib.util.spec_from_file_location("encore_setup", ENCORE / "encore-setup.py")
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    (tmp_path / "lib").mkdir()
    for name in m.OURS:
        (tmp_path / "lib" / name).write_bytes(name.encode())
    return m


FILES = {"java/jdk/lib/server/libjvm.so": b"jvm", "java/jdk/bin/java": b"java", "venture-framework.jar": b"f",
         "venture-java-bridge.jar": b"b", "libGLESv2.so": b"gl", "libEGL.so": b"egl", "libavcodec.so.62": b"av", "LICENSE": b"gpl",
         "licenses/angle/LICENSE": b"bsd", "venture": b"their launcher", "venture-runtime": b"their engine", "share/x.svg": b"logo"}


def release(m, monkeypatch, tmp_path, files=FILES, extra=()):
    """A release of Venture's with those files; what the program downloads."""
    raw = io.BytesIO()
    with tarfile.open(fileobj=raw, mode="w:gz") as tar:
        for name, data in [*(("Venture-linux-arm64/" + n, d) for n, d in files.items()), *extra]:
            info = tarfile.TarInfo(name)
            info.size, info.mode = len(data), 0o755 if name.endswith("/java") else 0o644
            tar.addfile(info, io.BytesIO(data))
    data = raw.getvalue()
    archive = tmp_path / "release.tar.gz"
    archive.write_bytes(data)
    monkeypatch.setattr(m, "SHA256", hashlib.sha256(data).hexdigest())
    monkeypatch.setattr(m, "SIZE", len(data))
    asked = []

    class Answer(io.BytesIO):
        status = 200

        def __enter__(self):
            return self

        def __exit__(self, *a):
            pass

    def urlopen(request, timeout):
        asked.append(request)
        start = request.get_header("Range")
        a = Answer(data[int(start[6:-1]):] if start else data)
        a.status = 206 if start else 200
        return a

    monkeypatch.setattr(m.urllib.request, "urlopen", urlopen)
    # the test's own stdin is empty, which means "stop" to the program
    hold = threading.Event()
    monkeypatch.setattr(m.sys, "stdin", type("In", (), {"buffer": type("B", (), {"read": staticmethod(hold.wait)})}))
    return data, asked


def said(capsys):
    return [json.loads(line) for line in capsys.readouterr().out.splitlines()]


@posix
def test_the_engine_is_put_together(setup, tmp_path, monkeypatch, capsys):
    _, asked = release(setup, monkeypatch, tmp_path)
    assert setup.main(["check"]) == 1
    assert said(capsys)[-1]["error"] == "engine"
    assert setup.main(["get"]) == 0
    assert said(capsys)[-1] == {"ok": True}
    engine = Path(setup.ENGINE)
    assert (engine / "encore-engine").read_bytes() == b"encore-engine" and os.access(engine / "encore-engine", os.X_OK)
    assert (engine / "java/jdk/lib/server/libjvm.so").read_bytes() == b"jvm" and (engine / "licenses/angle/LICENSE").exists()
    assert os.access(engine / "java/jdk/bin/java", os.X_OK)
    assert not (engine / "venture").exists() and not (engine / "venture-runtime").exists() and not (engine / "share").exists()
    assert setup.main(["check"]) == 0
    # a new version of our programs: put together again by itself, with nothing to download
    (tmp_path / "lib/encore-cli").write_bytes(b"newer")
    assert setup.main(["check"]) == 0
    assert len(asked) == 1 and (engine / "encore-cli").read_bytes() == b"newer"
    assert setup.main(["remove"]) == 0 and not engine.exists()


@posix
def test_an_interrupted_download_goes_on_and_a_wrong_file_is_refused(setup, tmp_path, monkeypatch, capsys):
    data, asked = release(setup, monkeypatch, tmp_path)
    base = Path(setup.DATA, "engine")
    base.mkdir(parents=True)
    (base / "venture.part").write_bytes(data[:100])
    assert setup.main(["get"]) == 0 and asked[0].get_header("Range") == "bytes=100-"
    setup.main(["remove"])
    base.mkdir()
    (base / "venture.part").write_bytes(b"x" * 100)  # something else's beginning
    capsys.readouterr()
    assert setup.main(["get"]) == 1 and said(capsys)[-1]["error"] == "download"
    assert not (base / "venture.part").exists() and not Path(setup.ENGINE).exists()
    assert setup.main(["get"]) == 0  # and the next try starts from nothing


@posix
def test_the_archive_writes_nowhere_else(setup, tmp_path, monkeypatch):
    release(setup, monkeypatch, tmp_path, extra=[("Venture-linux-arm64/java/../../../../out", b"no"), ("/java/abs", b"x")])
    assert setup.main(["get"]) == 0
    assert not list(tmp_path.rglob("out"))


def test_without_our_programs_nothing_is_downloaded(setup, tmp_path, monkeypatch, capsys):
    _, asked = release(setup, monkeypatch, tmp_path)
    (tmp_path / "lib/encore-engine").unlink()
    assert setup.main(["get"]) == 1 and not asked and said(capsys)[-1]["error"] == "engine"


@posix
def test_the_address_of_the_sign_in_comes_back_by_the_desktop(setup, tmp_path):
    got, came = [], threading.Event()
    setup.listen(lambda a: (got.append(a), came.set()))
    assert os.stat(setup.SOCKET).st_mode & 0o777 == 0o600  # for this user alone: the address opens a session
    address = "oculus://sso?token=0123456789abcdef&blob=" + "A" * 200000
    assert setup.main(["callback", address]) == 0
    assert came.wait(5) and got == [address]
    assert setup.main(["callback", "https://example.org/"]) == 1


def test_only_metas_pages_are_opened_or_watched(setup):
    for url in ("https://auth.meta.com/native_sso/confirm?a=b", "https://www.oculus.com/", "https://meta.com/x"):
        assert setup.META.match(url), url
    for url in ("http://auth.meta.com/", "https://meta.com.example.org/", "https://notmeta.com/", "file:///etc/passwd",
                "https://example.org/https://meta.com/"):
        assert not setup.META.match(url), url
    assert setup.main(["browse", "https://example.org/"]) == 1
    text = json.dumps({"frameId": "1", "url": "oculus://x?token=a&blob=b%3D", "reason": "scriptInitiated"})
    got = []
    assert setup.found(text, got.append) and got == ["oculus://x?token=a&blob=b%3D"]
    # typed keys and requests are never asked of Steam's debug port: they could hold a password
    source = (ENCORE / "encore-setup.py").read_text(encoding="utf-8")
    assert re.findall(r'ws\.call\("(\w+)\.', source) == ["Page"]


# --- Steam's library
class Steam:
    """Steam's functions, as the page answers them; `library`: its entries."""

    def __init__(self, missing=()):
        self.library, self.next, self.missing, self.art, self.icons = {}, 3000000000, missing, [], []

    def __call__(self, **op):
        if "remove" in op:
            if "remove" in self.missing:
                return {"missing": True}
            self.library.pop(op["remove"], None)
        elif "art" in op:
            self.art.append((op["id"], op["type"]))
        elif "icon" in op:
            self.icons.append(op["id"])
        elif "add" in self.missing:
            return {"missing": True}
        else:
            self.next += 1
            self.library[self.next] = (op["name"], op["args"])
            return {"id": self.next}
        return {"ok": True}


def test_steams_library_follows_what_is_installed(setup, tmp_path):
    steam, state, links = Steam(), {}, []

    def go(want):
        return list(setup.follow(want, state, steam, lambda *a: links.append(a)))

    app, one, two = {"name": "Encore"}, {"name": "One\nof  two"}, {"name": "Two"}
    go({"app": app, "10001": one})
    assert sorted(steam.library.values()) == [("Encore", ""), ("One of two", "play 10001")]
    assert go({"app": app, "10001": one}) == []  # nothing to do, nothing added twice
    go({"app": app, "10002": two})
    assert sorted(steam.library.values()) == [("Encore", ""), ("Two", "play 10002")]
    # taken out of Steam by hand: it does not come back
    steam.library.clear()
    go({"app": app, "10002": two})
    assert not steam.library and not links
    # never an entry of someone else's
    steam.library[42] = ("Another game", "")
    go({})
    assert steam.library == {42: ("Another game", "")} and state == {}


def test_a_new_steam_without_these_functions(setup):
    state, links = {}, []
    link = lambda *a: links.append(a)  # noqa: E731
    list(setup.follow({"10001": {"name": "One"}}, state, Steam(missing=("add",)), link))
    assert links == [("10001", "One")] and state == {"10001": None}  # the older way, once
    setup.dress({"10001": {"name": "One"}}, state, None)  # and no picture can be given to it
    list(setup.follow({}, state, Steam(missing=("add", "remove")), link))
    assert state == {}
    state = {"10001": 7}
    list(setup.follow({}, state, Steam(missing=("remove",)), link))
    assert state == {"10001": 7}  # tried again later


def test_an_entry_gets_its_pictures_when_they_come(setup):
    steam, want, state = Steam(), {"app": {"name": "Encore"}, "10001": {"name": "One"}}, {"app": 5, "10001": 6}
    drawn = []

    def draw(key, name):
        own, to = setup.art(key)
        os.makedirs(to, exist_ok=True)
        drawn.append((key, sorted(os.listdir(own)) if os.path.isdir(own) else []))
        for f in ("portrait.jpg", "hero.jpg", "wide.jpg", "icon.png") + (("logo.png",) if os.path.exists(own + "/logo") else ()):
            Path(to, f).write_bytes(b"x")

    setup.dress(want, state, steam, draw)
    assert drawn == [("app", []), ("10001", [])]  # at once, from the name: nothing waits for the network
    assert sorted(steam.art) == [(5, 0), (5, 1), (5, 3), (6, 0), (6, 1), (6, 3)] and steam.icons == [5, 6]
    setup.dress(want, state, steam, draw)
    assert len(drawn) == 2  # the same pictures are not given twice
    own = Path(setup.art("10001")[0])
    own.mkdir(parents=True)
    (own / "hero").write_bytes(b"a hero")
    (own / "logo").write_bytes(b"a logo")
    (own / "square.none").write_bytes(b"")  # Meta has none: not a picture
    steam.art.clear()
    setup.dress(want, state, steam, draw)
    assert drawn[2:] == [("10001", ["hero", "logo", "square.none"])] and sorted(steam.art) == [(6, 0), (6, 1), (6, 2), (6, 3)]
    # added again under another number (the state was lost): it needs them again
    state["10001"] = 9
    setup.dress(want, state, steam, draw)
    assert len(drawn) == 4

    def broken(key, name):
        raise subprocess.CalledProcessError(1, "encore-app")

    (own / "square").write_bytes(b"s")
    setup.dress(want, state, steam, broken)  # it keeps what it has, and the next time tries again
    setup.dress(want, state, steam, draw)
    assert len(drawn) == 5


@pytest.mark.skipif(sys.platform == "win32", reason="fcntl")
def test_no_entry_waits_for_a_picture(setup, monkeypatch, capsys):
    import fcntl
    steam, order = Steam(), []
    monkeypatch.setattr(setup, "steam_library", lambda: steam)
    monkeypatch.setattr(setup, "installed", lambda: {"10001": {"name": "One"}})
    monkeypatch.setattr(setup, "dress", lambda want, state, ask: order.append("dress %d" % len(steam.library)))

    def fetch(keys):
        with open(os.path.join(setup.DATA, "steam.lock"), "w") as f:
            fcntl.flock(f, fcntl.LOCK_EX | fcntl.LOCK_NB)  # free: another pass can go on meanwhile
        order.append("fetch " + " ".join(keys))
        raise subprocess.TimeoutExpired("encore-cli", 1)

    monkeypatch.setattr(setup, "fetch", fetch)
    setup.steam(False)
    assert order == ["dress 2", "fetch 10001", "dress 2"]
    assert capsys.readouterr().out.splitlines() == ['{"entries": true}', '{"ok": true}']


def test_the_kinds_of_pictures_are_the_same_everywhere(setup):
    rules = (GAMES / "files/src/encore/rules.h").read_text(encoding="utf-8")
    table = rules[rules.index("kPictures[]"):rules.index("}};", rules.index("kPictures[]"))]
    assert set(re.findall(r'"([a-z]+)"\}', table + "}")) == set(setup.KINDS)
    slots = (ENCORE / "art.h").read_text(encoding="utf-8")
    assert {name for _, name in setup.PLACES} <= set(re.findall(r'"([a-z]+\.(?:jpg|png))"', slots)) | {"logo.png"}


def test_a_games_name_makes_one_line_of_its_entry(setup):
    text = setup.entry_text("12345", "Bad\nExec=rm\tname \\ x")
    assert text.splitlines()[2] == "Name=Bad Exec=rm name \\\\ x" and "\nExec=/usr/local/bin/encore play 12345\n" in text
    assert "\nExec=rm" not in text and "\nExec=/usr/local/bin/encore\n" in setup.entry_text("app", "Encore")


@posix
@pytest.mark.parametrize("answer, shown", [('{"error":"not-owned","text":"x"}', "10001 not-owned"), ('{"exit":0,"ok":true}', None),
                                           ('{"error":"cancelled","text":""}', None)])
def test_a_game_started_from_steam_opens_the_window_only_to_say_why_not(tmp_path, answer, shown):
    for name, text in (("encore-run", "#!/bin/sh\necho '{\"started\":true}'\necho '%s'\n" % answer),
                       ("encore-app", "#!/bin/sh\necho \"$ENCORE_SHOW\" >%s/shown\n" % tmp_path), ("encore-setup.py", "")):
        (tmp_path / name).write_text(text)
        (tmp_path / name).chmod(0o755)
    script = (ENCORE / "encore").read_text(encoding="utf-8").replace("L=/usr/local/lib/encore", "L=%s" % tmp_path)
    subprocess.run(["sh", "-c", script, "encore", "play", "10001"], check=True, timeout=20)
    assert (tmp_path / "shown").exists() == bool(shown)
    if shown:
        assert (tmp_path / "shown").read_text().strip() == shown


# --- the words
def used_words():
    view = (ENCORE / "view.cpp").read_text(encoding="utf-8")
    words = set(re.findall(r'words\((?:[^()"]*\? )?"([\w.]+)"', view)) | set(re.findall(r': "(\w+)"[,)]', view))
    words -= {"Encore"}  # its name, the same in every language
    words |= set(re.findall(r'fact\("(\w+)"', view)) | {"aboutVenture", "aboutSource", "aboutUnofficial"}
    return {w for w in words if w != "error."}


def test_every_word_the_app_shows_exists_and_no_other(root):
    en = json.loads(Path(root, "src/q1lang/lang/en.json").read_text(encoding="utf-8"))
    have = {k[len("encore."):] for k in en if k.startswith("encore.")}
    errors = {k[len("error."):] for k in have if k.startswith("error.")}
    assert used_words() == {k for k in have if not k.startswith("error.")}
    # each word an error can be has a sentence; two are never shown
    rules = (GAMES / "files/src/encore/rules.h").read_text(encoding="utf-8")
    kinds = set(re.findall(r'"([\w-]+)"', rules[rules.index("kErrors[]"):rules.index("};")]))
    assert kinds - {"usage", "cancelled"} == errors - {"engine"}
    python = (ENCORE / "encore-setup.py").read_text(encoding="utf-8")
    assert set(re.findall(r'Refused\("([\w-]+)"', python)) <= errors | {"usage", "cancelled"}


# --- the engine's folder
def test_the_rules_of_encore_cli(build_native):
    exe = build_native('#include "encore/rules.h"\n#include <cassert>\n#include <string>\n' + r"""
    int main() {
        using namespace encore;
        assert(app_id("2448060205267927") && !app_id("") && !app_id("0123456") && !app_id("12a45") && !app_id("1234"));
        assert(!app_id("123456789012345678901") && !app_id("12345 "));
        assert(fits(1'000'000'000, 0, 1'500'000'000) && !fits(1'000'000'000, 0, 1'499'999'999));
        assert(fits(1'000'000'000, 900'000'000, 600'000'000) && fits(10, 900, 500'000'000)); // what is there counts
        auto is = [](const char *text, const char *word) { return std::string(error_word(text, "stopped")) == word; };
        assert(is("Meta says this account does not own this game.", "not-owned"));
        assert(is("Refresh your library: ownership could not be verified for this download.", "not-owned"));
        assert(is("No downloadable live Quest release was returned.", "no-version"));
        assert(is("Could not resolve host: graph.oculus.com", "offline") && is("Not signed in to Meta.", "signed-out"));
        assert(is("Meta graphql failed (HTTP 500). Try signing in again.", "meta")); // Meta's trouble does not sign one out
        assert(is("Meta graphql failed (HTTP 400 OAuthException code 190). Try signing in again.", "signed-out"));
        assert(is("Meta me failed (HTTP 401). Try signing in again.", "signed-out"));
        assert(is("Network transfer failed (Timeout was reached). Check your connection and retry.", "offline"));
        assert(is("ANGLE: GL_OUT_OF_MEMORY (x)", "memory") && is("anything else", "stopped"));
        for (auto word : kErrors) assert(!word.empty());
        // pictures: Meta's delivery servers over https, nothing else
        for (auto url : {"https://scontent-cdg4-1.oculuscdn.com/v/a.webp?stp=dst-webp&oh=1", "https://scontent.xx.fbcdn.net/x"})
            assert(picture_address(url));
        for (auto url : {"http://scontent.oculuscdn.com/a", "https://oculuscdn.com.example.org/a", "https://example.org/.oculuscdn.com",
                         "https://x@scontent.oculuscdn.com/a", "https://scontent.oculuscdn.com:8443/a", "https://notoculuscdn.com/a",
                         "https://www.meta.com/a", "https://graph.oculus.com/me?access_token=x", "file:///etc/passwd", "",
                         "https://a.oculuscdn.com/ b"})
            assert(!picture_address(url));
        assert(picture_bytes(std::string("RIFF....WEBPVP8 ....", 20)) && picture_bytes("\xff\xd8\xff\xe0"));
        assert(!picture_bytes("<html>") && !picture_bytes("RIFF....WAVEfmt ....") && !picture_bytes(""));
        const std::string page = R"(x{"hero_image":{"uri":"https:\/\/scontent-a.oculuscdn.com\/v\/h.webp?a=1\u0026b=2","w":1}})";
        assert(page_hero(page) == "https://scontent-a.oculuscdn.com/v/h.webp?a=1&b=2");
        assert(page_hero(R"({"hero_image":{"uri":"https:\/\/example.org\/h"}})").empty() && page_hero("no").empty());
        assert(page_hero(R"({"hero_image":{"uri":"https:\/\/a.oculuscdn.com\)").empty()); // cut short
    }""", lang="c++", flags=["-std=c++20", "-I" + str(GAMES / "files/src")])
    subprocess.run([exe], check=True, timeout=10)


def test_the_engine_says_whose_it_is():
    upstream = (GAMES / "upstream").read_text(encoding="utf-8")
    version, commit, release_sum = (re.search(r"^%s=(\S+)$" % k, upstream, re.M).group(1)
                                    for k in ("VERSION", "COMMIT", "RELEASE_SHA256"))
    notice = (GAMES / "NOTICE.md").read_text(encoding="utf-8")
    assert version in notice and commit in notice and "GNU General Public License" in notice
    assert "GNU GENERAL PUBLIC LICENSE" in (GAMES / "LICENSE").read_text(encoding="utf-8")[:200]
    # the headset takes the same release as the engine is built for
    setup = (ENCORE / "encore-setup.py").read_text(encoding="utf-8")
    assert 'VERSION = "%s"' % version in setup and 'SHA256 = "%s"' % release_sum in setup
    for f in (GAMES / "files").rglob("*"):
        if f.is_file():
            assert "SPDX-License-Identifier: GPL-3.0-or-later" in f.read_text(encoding="utf-8"), f
    # and nothing of that folder is in the app, which is under the repository's licence
    for f in ENCORE.iterdir():
        if f.suffix in (".h", ".cpp"):
            assert "questgames/" not in "".join(re.findall(r"#include.*", f.read_text(encoding="utf-8")))


def test_ownership_is_asked_before_each_start():
    """The owner's rule: a game that is not owned does not start. The order in play(): no answer, no process."""
    cli = (GAMES / "files/src/encore/cli.cpp").read_text(encoding="utf-8")
    play = cli[cli.index("int play("):]
    assert play.index("plan.local") < play.index("owned_listing(id)") < play.index('"not-owned"') < play.index("process.spawn")
    patch = (GAMES / "patches/02-meta-only.patch").read_text(encoding="utf-8")
    assert re.search(r"^-.*override_apk", patch, re.M) and re.search(r'^\+.*"not-entitled"', patch, re.M)
    # and a picture is asked for without the account: no token near these requests
    look = cli[cli.index("void look("):cli.index("int art(")]
    assert "token" not in look.replace("no token and no name", "") and "session" not in look and "get_image(url)" in look
    cut = (GAMES / "cut.txt").read_text(encoding="utf-8").split()
    assert "src/common/library/import.cpp" in cut and "src/common/android/adb.cpp" in cut
