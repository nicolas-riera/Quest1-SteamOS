"""Meta PC games (src/metapc, src/questgames encore/pc_games.h), docs/meta-pc-games.md: the rules for Meta's lists, the entries in Steam's library, a game's
start with made-up programs in the place of the store and of Proton, and the numbers between Meta's way and SteamVR's. No account, no network."""
import importlib.util
import json
import os
import shutil
import subprocess
import sys
import time
import zipfile
from pathlib import Path

import pytest

from conftest import ROOT

METAPC = Path(ROOT, "src/metapc")
GAMES = Path(ROOT, "src/questgames/files/src")


@pytest.fixture
def setup(tmp_path, monkeypatch):
    monkeypatch.setenv("XDG_DATA_HOME", str(tmp_path / "share"))
    monkeypatch.setenv("METAPC_ENCORE", str(Path(ROOT, "src/encore")))
    monkeypatch.setenv("ENCORE_LIB", str(tmp_path / "lib"))
    spec = importlib.util.spec_from_file_location("metapc_setup", METAPC / "metapc-setup.py")
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    return m


def status(tmp_path, games):
    (tmp_path / "lib").mkdir(exist_ok=True)
    run = tmp_path / "lib/encore-run"
    (tmp_path / "lib/status").write_text(json.dumps({"ok": True, "installed": games}) + "\n")
    run.write_text("#!/bin/sh\nexec cat '%s'\n" % (tmp_path / "lib/status"))
    run.chmod(0o755)


GAME = {"id": "10001", "name": "One", "program": "Bin/One.exe", "arguments": "", "complete": True}


@pytest.mark.skipif(sys.platform == "win32", reason="runs a shell script as the store program, as the headset does")
def test_steams_library_gets_the_games_with_their_proton(setup, tmp_path):
    e = setup.encore()
    status(tmp_path, [GAME, dict(GAME, id="10002", name="Half", complete=False)])
    want = e.wanted()
    assert {k: g["name"] for k, g in want.items()} == {"app": "Meta PC games", "10001": "One (Meta PC)"}  # not what is half there
    told, state = [], {}

    def steam(**op):
        told.append(op)
        return {"id": len(told)}

    list(e.follow(want, state, steam, e.by_link))
    folder = str(tmp_path / "share/meta-pc/data/games/10001")
    assert told[0] == {"name": "Meta PC games", "exe": '"/usr/local/bin/metapc"', "dir": '"/usr/local/bin"', "args": ""}
    assert told[1] == {"name": "One (Meta PC)", "exe": '"%s/Bin/One.exe"' % folder, "dir": '"%s"' % folder, "vr": True, "tool": "quest1-sarek",
                       "args": "%s/metapc-run 10001 %%command%%" % (tmp_path / "lib")}
    assert state == {"app": 1, "10001": 2}
    # a Steam that cannot do it says so: the older way would start the game without a Proton
    with pytest.raises(OSError):
        list(e.follow(want, {}, lambda **op: {"missing": True}, e.by_link))
    # its state and its pictures are not Encore's
    assert e.STATE == str(tmp_path / "share/meta-pc/steam.json") and "/meta-pc/" in e.art("10001")[0]


@pytest.mark.skipif(sys.platform == "win32", reason="runs a shell script as the store program, as the headset does")
def test_only_plain_words_of_metas_reach_the_command_line(setup, tmp_path):
    e = setup.encore()
    for words, given in (("-vr -quality=low", " -vr -quality=low"), ("  ", ""), ('-gamemode="a b"', ' -gamemode="a b"'), ('-a "b', ""), ('"$(id)"', ""), ("-a; rm -r ~", ""), ("$(id)", ""), ("-a\n-b", ""), ("'", "")):
        status(tmp_path, [dict(GAME, arguments=words)])
        assert e.entry("10001", "One")["args"].endswith("10001 %command%" + given), words


def test_steam_marks_the_entry_as_vr_and_takes_the_proton(setup):
    """The functions of Steam's that the page's code calls, by their names, and only for an entry that asks for them."""
    js = setup.encore().JS
    assert 'if (op.vr) await set("SetShortcutIsVR", true);' in js and 'if (op.tool) await set("SpecifyCompatTool", op.tool);' in js


@pytest.mark.skipif(sys.platform == "win32", reason="runs a shell script as the store program, as the headset does")
def test_play_starts_the_entry(setup, tmp_path, monkeypatch, capsys):
    (tmp_path / "bin").mkdir()
    steam = tmp_path / "bin/steam"
    steam.write_text("#!/bin/sh\necho \"$1\" >%s/asked\n" % tmp_path)
    steam.chmod(0o755)
    monkeypatch.setenv("PATH", "%s:%s" % (tmp_path / "bin", os.environ["PATH"]))
    assert setup.main(["play", "10001"]) == 1 and json.loads(capsys.readouterr().out)["error"] == "not-installed"
    (tmp_path / "share/meta-pc").mkdir(parents=True)
    (tmp_path / "share/meta-pc/steam.json").write_text('{"10001": 3000000001}')
    assert setup.main(["play", "10001"]) == 0 and json.loads(capsys.readouterr().out) == {"ok": True}
    assert (tmp_path / "asked").read_text() == "steam://rungameid/%d\n" % (3000000001 * 2 ** 32 + 0x02000000)
    assert setup.main(["check"]) == 0 and json.loads(capsys.readouterr().out) == {"ok": True}  # the window asks it first


def test_the_rules_for_metas_lists(build_native, tmp_path):
    with zipfile.ZipFile(tmp_path / "one.zip", "w", zipfile.ZIP_DEFLATED) as z:
        z.writestr("manifest.json", "{}" * 50)
    packed = (tmp_path / "one.zip").read_bytes()
    begins = 30 + len("manifest.json") + int.from_bytes(packed[28:30], "little")
    exe = build_native('#include "encore/pc_rules.h"\n#include <cassert>\n#include <fstream>\n#include <iterator>\n' + r"""
    int main(int, char **a) {
        using namespace encore::pc;
        assert(place("bin\\win_x64\\Climb.exe") == "bin/win_x64/Climb.exe" && place("a b/c.d") == "a b/c.d" && place("..x/y..") == "..x/y..");
        for (const char *bad : {"", "/etc/passwd", "\\\\host\\x", "C:\\x", "a/../../b", "..", "a/./b", "a//b", "a/"}) assert(place(bad).empty());
        assert(place(std::string("a\0b", 3)).empty());
        assert(windows_program("Epic Fun.exe") && windows_program("A.EXE") && !windows_program(".exe") && !windows_program("a.apk") && !windows_program("exe"));
        // the account's token is in the address: it goes to this server and to nobody who only looks like it
        assert(delivery("https://securecdn.oculus.com/binaries/download/?id=1"));
        for (const char *bad : {"http://securecdn.oculus.com/", "https://securecdn.oculus.com.evil.net/", "https://securecdn.oculus.com", "https://securecdn.oculus.com" "@" "evil.net/",
                                "https://evil.net/https://securecdn.oculus.com/", "https://securecdn.oculus.com/a b"}) assert(!delivery(bad));
        std::ifstream f(a[1], std::ios::binary);
        const std::string z((std::istreambuf_iterator<char>(f)), {});
        assert(first_in_zip(z) == std::size_t(std::stoi(a[2])));
        assert(!first_in_zip("") && !first_in_zip(z.substr(0, 29)) && !first_in_zip(z.substr(0, 35)) && !first_in_zip("x" + z));
        for (const auto &front : kFronts) assert(checksum(front.sha256) && front.packed < front.size);
        assert(!checksum("") && !checksum(std::string(64, 'g')) && !checksum(std::string(63, 'a')) && checksum(std::string(64, 'a')));
    }""", flags=("-std=c++20", "-I" + str(GAMES)))
    subprocess.run([exe, str(tmp_path / "one.zip"), str(begins)], check=True)


@pytest.fixture
def launcher(tmp_path, build_native):
    """metapc-run beside a made-up store program and our libraries' names; go(script): what Proton would be, as a shell script."""
    if sys.platform != "linux":
        pytest.skip("Linux")
    lib, home = tmp_path / "lib", tmp_path / "home"
    lib.mkdir()
    (home / "meta-pc/data/locks").mkdir(parents=True)
    (home / "meta-pc/data/fronts").mkdir()
    exe = build_native((METAPC / "metapc-run.c").read_text(encoding="utf-8"), lang="c")
    shutil.copy(exe, lib / "metapc-run")
    for name in ("LibOVRRTImpl64_1.dll", "LibOVRRTImpl32_1.dll", "LibOVRPlatformImpl64_1.dll", "LibOVRPlatformImpl32_1.dll", "metapc-start.exe"):
        (lib / name).write_text("ours " + name)
    store = lib / "metapc-store"

    def go(script, owned='{"entitled":true}', who='{"who":"777"}', wait=True):
        store.write_text("#!/bin/sh\necho \"$*\" >>%s/asked\ncase $1 in owned) echo '%s';; who) echo '%s';; fronts) echo '{\"ok\":true}';; esac\n%s" % (tmp_path, owned, who, 'case "$1%s" in owned*error*) exit 1;; esac\n' % owned.replace('"', "")))
        store.chmod(0o755)
        proton = tmp_path / "proton"
        proton.write_text("#!/bin/sh\n" + script)
        proton.chmod(0o755)
        p = subprocess.Popen([str(lib / "metapc-run"), "10001", str(proton), "run", "/g/Bin/One.exe", "-vr"], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
                             env=dict(os.environ, XDG_DATA_HOME=str(home)))
        return (p.communicate(timeout=30), p.returncode) if wait else p

    go.data, go.store = home / "meta-pc/data", store
    return go


ASK = """exec %s -c '
import os, socket
def ask(words):
    s = socket.create_connection(("127.0.0.1", int(os.environ["QUEST1_METAPC_ASK"])))
    s.sendall(words.encode())
    return s.recv(64).decode().strip()
print(*map(ask, ["owned 10001\\n", "who\\n", "owned 10002\\n", "anything\\n"]), sep="|")'
""" % sys.executable


def test_a_game_starts_with_its_libraries_and_its_own_windows_folder(launcher):
    (out, _), code = launcher('echo "$*"; printf "%s\\n" "$LIBOVR_DLL_DIR|$WINEPATH|$STEAM_COMPAT_DATA_PATH"; exit 7')
    words, where = out.splitlines()
    fronts = launcher.data / "fronts"
    assert words == "run %s/metapc-start.exe /g/Bin/One.exe -vr" % fronts and code == 7  # the signal first, then the game with its words
    windows = "Z:" + str(fronts).replace("/", "\\")
    assert where == "%s|%s|%s" % (windows, windows, launcher.data / "windows/10001") and (launcher.data / "windows/10001").is_dir()
    assert (fronts / "LibOVRRTImpl64_1.dll").read_text() == "ours LibOVRRTImpl64_1.dll" and len(list(fronts.iterdir())) == 5


def test_a_game_hears_what_meta_says_and_nothing_else(launcher):
    """Only Meta's own yes is a yes. No answer, an error or words that are not understood are none."""
    assert launcher(ASK)[0][0] == "yes|777|unknown|unknown\n"
    # what it says later in the game is not what it said at the start
    assert launcher("sed -i 's/true/false/' %s\n" % launcher.store + ASK)[0][0] == "no|777|unknown|unknown\n"
    assert launcher("sed -i 's/{.entitled.:true}//; s/{.who.*777.}//' %s\n" % launcher.store + ASK)[0][0] == "unknown|unknown|unknown|unknown\n"


def test_a_game_that_meta_does_not_say_yes_for_does_not_start(launcher, tmp_path, monkeypatch):
    (tmp_path / "bin").mkdir()
    (tmp_path / "bin/metapc").write_text("#!/bin/sh\necho \"window: $ENCORE_SHOW\"\n")
    (tmp_path / "bin/metapc").chmod(0o755)
    monkeypatch.setenv("PATH", "%s:%s" % (tmp_path / "bin", os.environ["PATH"]))
    for said, why in (('{"entitled":false}', "not-owned"), ('{"error":"offline","text":"no net"}', "offline"), ('{"error":"signed-out"}', "signed-out"),
                      ("", "meta"), ('{"entitled":"true"}', "meta"), ('{"entitled":true,"x":1}', "meta")):
        assert launcher("echo started", owned=said)[0][0] == "window: 10001 %s\n" % why, said


def test_steams_menu_is_closed_once_at_the_first_picture(launcher, tmp_path, monkeypatch):
    """Worn, 2026-12-31: the menu stayed open over the game, which had no hands and heard no button."""
    (tmp_path / "bin").mkdir()
    (tmp_path / "bin/vrdash").write_text("#!/bin/sh\necho \"$*\" >>%s/closed\n" % tmp_path)
    (tmp_path / "bin/vrdash").chmod(0o755)
    monkeypatch.setenv("PATH", "%s:%s" % (tmp_path / "bin", os.environ["PATH"]))
    launcher("exit 0")
    assert not (tmp_path / "closed").exists()
    shown = ASK.replace('"owned 10002\\n", "anything\\n"', '"shown\\n", "shown\\n"')
    assert shown != ASK and launcher(shown + "; sleep 1")[0][0] == "yes|777|unknown|unknown\n"
    for _ in range(50):
        if (tmp_path / "closed").exists():
            break
        time.sleep(.1)
    assert (tmp_path / "closed").read_text() == "close\n"


def test_a_game_is_not_started_twice(launcher):
    first = launcher("echo up; sleep 20", wait=False)
    try:
        assert first.stdout.readline() == "up\n"
        (_, said), code = launcher("echo up")
        assert code == 1 and "runs already" in said
    finally:
        first.kill()
        first.communicate()


def test_between_metas_numbers_and_steamvrs(build_native):
    exe = build_native((METAPC / "test_ovr_math.c").read_text(encoding="utf-8"), lang="c", flags=("-I" + str(METAPC), "-lm"))
    assert subprocess.run([exe], capture_output=True, text=True, check=True).stdout == "ok\n"


def test_nothing_of_metas_is_here_and_the_account_is_apart(root):
    """Meta's libraries are fetched by each headset (encore/pc_rules.h, kFronts). The window of the PC games has an account and a folder of its own."""
    assert not [p.name for p in METAPC.iterdir() if p.suffix in (".dll", ".exe", ".lib")]
    assert "/meta-pc/data" in (METAPC / "metapc-store").read_text() and "/meta-pc/data" in (METAPC / "metapc-run.c").read_text()
    main = Path(root, "src/encore/main.cpp").read_text()
    assert '(Pc ? "/meta-pc/filter" : "/encore/filter")' in main


def test_how_much_room_is_missing_is_said_in_gigabytes(build_native, tmp_path):
    main = tmp_path / "gb.cpp"
    main.write_text('#include <cassert>\n#include "encore/pc_rules.h"\nint main() { using encore::pc::gigabytes;\n'
                    '  assert(gigabytes(11600000000ull) == "11.6 GB" && gigabytes(1) == "0.1 GB" && gigabytes(2000000001ull) == "2.1 GB"); }\n')
    assert subprocess.run([build_native(main, ["-std=c++20", "-I", os.path.join(ROOT, "src/questgames/files/src")])]).returncode == 0


def test_how_much_room_is_missing_is_said_in_gigabytes(build_native):
    text = ('#include <cassert>\n#include "encore/pc_rules.h"\nint main() { using encore::pc::gigabytes;\n'
            '  assert(gigabytes(11600000000ull) == "11.6 GB" && gigabytes(1) == "0.1 GB" && gigabytes(2000000001ull) == "2.1 GB"); }\n')
    assert subprocess.run([build_native(text, flags=("-std=c++20", "-I" + str(GAMES)))]).returncode == 0
