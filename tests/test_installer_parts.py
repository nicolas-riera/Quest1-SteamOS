"""The parts the installer takes out of Valve's and Meta's files: Meta's OTA read piece by piece (installer/payload.py),
ext4 trees (ext4read.py, treecopy.py), Holo's package databases, Valve's manifests, zips (parts.py)."""
import bz2
import contextlib
import hashlib
import io
import json
import lzma
import os
import re
import shutil
import stat
import struct
import subprocess
import sys
import tarfile
import zipfile

import pytest

import ext4read
import parts
import payload
import q1net
import sysroot
from conftest import ROOT
from httprange import Server

BS = 4096


# --- Meta's OTA -------------------------------------------------------------------------------------------------------

def vint(n):
    out = b""
    while True:
        out += bytes([n & 0x7F | (0x80 if n > 0x7F else 0)])
        n >>= 7
        if not n:
            return out


def field(n, v):
    return vint(n << 3) + vint(v) if isinstance(v, int) else vint(n << 3 | 2) + vint(len(v)) + v


def ota(partitions):
    """A full A/B OTA: {partition: image}; its blocks as raw, bz2, xz and zero operations in turn. (zip, metadata sha256)"""
    blob, man = b"", field(3, BS)
    for name, img in partitions.items():
        ops = b""
        for k, off in enumerate(range(0, len(img), 4 * BS)):
            piece = img[off:off + 4 * BS]
            t = 6 if not any(piece) else (0, 1, 8)[k % 3]
            ext = field(1, off // BS) + field(2, len(piece) // BS)
            op = field(1, t)
            if t != 6:
                raw = {0: bytes, 1: bz2.compress, 8: lzma.compress}[t](piece)
                op += field(2, len(blob)) + field(3, len(raw)) + field(8, hashlib.sha256(raw).digest())
                blob += raw
            ops += field(8, op + field(6, ext))
        info = field(1, len(img)) + field(2, hashlib.sha256(img).digest())
        man += field(13, field(1, name.encode()) + field(7, info) + ops)
    meta = struct.pack(">4sQQI", b"CrAU", 2, len(man), 7) + man
    z = io.BytesIO()
    with zipfile.ZipFile(z, "w", zipfile.ZIP_STORED) as f:
        f.writestr("META-INF/x", b"some bytes before")
        f.writestr("payload.bin", meta + b"SIGNED." + blob)
    return z.getvalue(), hashlib.sha256(meta).hexdigest()


def image(n=64):
    return b"".join(bytes(BS) if 8 <= i < 16 else bytes([i]) * BS for i in range(n))


def test_an_ota_partition_is_read_without_the_rest():
    z, meta = ota({"other": image(200), "system": image()})
    with Server({"/ota.zip": z}) as s:
        pl = payload.Payload({"url": s.url + "/ota.zip", "size": len(z), "payload_sha256": meta}, q1net.Remote())
        r, size, sha = pl.partition("system")
        n = len(s.log)
        assert r.read_at(20 * BS + 5, 10) == image()[20 * BS + 5:20 * BS + 15]
        assert len(s.log) == n + 1  # one operation
        assert r.read_at(0, size) == image() and sha == hashlib.sha256(image()).hexdigest()
        r.close()


def test_a_changed_ota_is_refused(monkeypatch):
    monkeypatch.setattr(q1net, "RETRY_WAIT", 0)
    z, meta = ota({"system": image()})
    with Server({"/ota.zip": z}) as s:
        src = {"url": s.url + "/ota.zip", "size": len(z), "payload_sha256": meta}
        with pytest.raises(q1net.Error, match="metadata"):
            payload.Payload(dict(src, payload_sha256="0" * 64), q1net.Remote())
        pl = payload.Payload(src, q1net.Remote())
        at = z.index(b"SIGNED.") + 7  # the first operation's data
        s.files["/ota.zip"] = z[:at] + b"X" + z[at + 1:]
        r, _, _ = pl.partition("system")
        with pytest.raises(q1net.Error, match="corrupt"):
            r.read_at(0, 16 * BS)
        r.close()


# --- ext4 -------------------------------------------------------------------------------------------------------------

@pytest.fixture
def ext4(tmp_path):
    if sys.platform != "linux" or not shutil.which("mkfs.ext4"):
        pytest.skip("needs mkfs.ext4")
    d = tmp_path / "src"
    for rel, text in {"system/lib64/a.so": "a" * 100000, "system/lib/b.so": "b", "system/lib/rfsa/dsp.so": "dsp",
                      "system/app/X/X.apk": "apk", "system/etc/deep/er/c.conf": "c"}.items():
        (d / rel).parent.mkdir(parents=True, exist_ok=True)
        (d / rel).write_text(text)
    os.symlink("lib64/a.so", d / "system/link")
    os.chmod(d / "system/etc/deep/er/c.conf", 0o640)
    os.utime(d / "system/lib64/a.so", (1500000000, 1500000000))
    img = str(tmp_path / "x.img")
    subprocess.run(["mkfs.ext4", "-q", "-d", str(d), img, "8M"], check=True)
    return img, tmp_path


class Counting(q1net.FileReader):
    planned = 0

    def plan(self, ranges):
        self.planned = len(ranges)


def test_an_ext4_tree_is_copied_with_the_patterns_of_meta_exclude(ext4):
    img, tmp = ext4
    r = Counting(img)
    with open(os.path.join(ROOT, "installer", "meta-exclude.txt"), encoding="utf-8") as f:
        ex = [l.strip() for l in f if l.strip() and l[0] != "#"]
    out = str(tmp / "out")
    os.mkdir(out)
    ext4read.Ext4(r).copy("/", out, ex)
    got = sorted(os.path.relpath(os.path.join(p, n), out) for p, _, fs in os.walk(out) for n in fs)
    assert got == ["system/etc/deep/er/c.conf", "system/lib/rfsa/dsp.so", "system/lib64/a.so", "system/link"]
    assert os.readlink(out + "/system/link") == "lib64/a.so"
    st = os.stat(out + "/system/etc/deep/er/c.conf")
    assert stat.S_IMODE(st.st_mode) == 0o640 and os.stat(out + "/system/lib64/a.so").st_mtime == 1500000000
    # again after an interruption: only what is missing or not whole is read
    with open(out + "/system/lib64/a.so", "r+") as f:
        f.truncate(50)
    os.remove(out + "/system/lib/rfsa/dsp.so")
    ext4read.Ext4(r).copy("/", out, ex)
    assert r.planned == 2 and os.path.getsize(out + "/system/lib64/a.so") == 100000


# --- components ---------------------------------------------------------------------------------------------------------

def test_vdf():
    text = '"win" { "version" "123" "pkg" { "file" "a.zip" "size" "10" } "empty" { } }'
    assert parts.vdf(text) == {"win": {"version": "123", "pkg": {"file": "a.zip", "size": "10"}, "empty": {}}}
    assert parts.vdf(r'"k" "a \"b\" c"') == {"k": r'a \"b\" c'}


@pytest.mark.parametrize("xz", [False, True])
def test_pacman_db(xz):
    b = io.BytesIO()
    with tarfile.open(fileobj=b, mode="w:xz" if xz else "w") as t:
        d = b"%FILENAME%\na-1:2-1.pkg\n\n%NAME%\na\n\n%DEPENDS%\nb>=1\nc\n\n%SHA256SUM%\nabc\n"
        i = tarfile.TarInfo("a-1:2-1/desc")
        i.size = len(d)
        t.addfile(i, io.BytesIO(d))
    assert parts.pacman_db(b.getvalue()) == {"a": {"FILENAME": ["a-1:2-1.pkg"], "NAME": ["a"], "DEPENDS": ["b>=1", "c"],
                                                        "SHA256SUM": ["abc"]}}


def test_offline_conf():
    text = "[options]\nColor\nNoExtract = old\nCheckSpace\n\n[core]\nSigLevel = Optional\nInclude = /etc/pacman.d/mirrorlist\n" \
           "\n[mine]\nServer = https://example.org/$repo\n"
    out = parts.offline_conf(text, ["usr/lib/modules/*"], ["core", "extra"])
    assert "[core]" in out and "mine" not in out and "example.org" not in out
    assert out.startswith("[options]\nCacheDir = /run/q1pkgs/\nNoExtract = usr/lib/modules/*\nColor\n")
    assert "mirrorlist" not in out and "old" not in out and "CheckSpace" not in out and "SigLevel = Never" in out


def test_packages_with_a_damaged_file():
    said = """warning: bash: /usr/bin/bash (Size mismatch)
warning: bash: /usr/bin/bash (SHA256 checksum mismatch)
warning: bash: /etc/skel/.bashrc (Modification time mismatch)
bash: 159 total files, 2 altered files
backup file: filesystem: /etc/fstab (Size mismatch)
warning: glibc: /usr/share/man/man1/ldd.1 (No such file or directory)
warning: systemd: /usr/lib/systemd/system/ours.service (Size mismatch)
warning: gcc-libs: /usr/lib/libstdc++.so.6 (Symlink path mismatch)
warning: gtk3: /usr/share/a b/c d (No such file or directory)
""".splitlines()
    bad = parts.damaged(said, ["usr/share/man/*"], {"usr/lib/systemd/system/ours.service"})
    assert bad == {"bash": ["/usr/bin/bash"], "gcc-libs": ["/usr/lib/libstdc++.so.6"], "gtk3": ["/usr/share/a b/c d"]}


def test_a_warning_in_the_middle_of_a_line():
    """As the headset said it on 2026-12-23: the deleted konsole was missed, and samba and VLC were installed again for nothing."""
    said = """harfbuzz: 68 total filewarning: konsole: /usr/bin/konsole (No such file or directory)
s, 0 altered files
warning: libvlc: /usr/lib/vlc/plugins/plugins.dat (Size mismatch)
warning: samba: /usr/lib/python3.13/site-packages/samba (No such file or directory)
warning: samba: /usr/share/samba (No such file or directory)
warning: samba: /var/lib/samba/private (No such file or directory)
""".splitlines()
    slim = ["usr/lib/python3*/site-packages/samba/*", "usr/share/samba/*"]
    assert parts.damaged(said, slim, set()) == {"konsole": ["/usr/bin/konsole"]}


def test_unzip_modes_and_bad_paths(tmp_path):
    z = tmp_path / "a.zip"
    with zipfile.ZipFile(z, "w") as f:
        for name, data in (("top/prog", b"\x7fELF.."), ("top/run.sh", b"#!/bin/sh\n"), ("top/data", b"x")):
            i = zipfile.ZipInfo(name)
            i.create_system = 0
            f.writestr(i, data)
    parts.unzip(str(z), str(tmp_path / "o"), strip=1)
    assert sorted(os.listdir(tmp_path / "o")) == ["data", "prog", "run.sh"]
    if sys.platform != "win32":
        assert [os.stat(tmp_path / "o" / n).st_mode & 0o777 for n in ("data", "prog", "run.sh")] == [0o644, 0o755, 0o755]
    with zipfile.ZipFile(z, "w") as f:
        f.writestr("top/../../evil", b"x")
    with pytest.raises(q1net.Error, match="bad path"):
        parts.unzip(str(z), str(tmp_path / "o"), strip=1)


def test_sources_are_all_pinned():
    with open(os.path.join(ROOT, "installer", "sources.json"), encoding="utf-8") as f:
        s = json.load(f)
    hashes = [s["holo_rootfs"]["sha256"], s["steam_frame_ota"]["raucb_sha256"], s["steam_frame_ota"]["rootfs_sha256"],
              s["meta_ota"]["payload_sha256"], s["hands_v72"]["payload_sha256"], s["hands_v72"]["q1_models"]["sha256"],
              s["charger_font"]["sha256"], s["sense_models"]["sha256"], *(f["sha256"] for f in s["frame_hud"]["files"]), *s["holo_packages"]["db_sha256"].values()]
    assert all(re.fullmatch("[0-9a-f]{64}", h) for h in hashes)
    assert set(s["holo_packages"]["db_sha256"]) == set(s["holo_packages"]["repos"])
    # a snapshot's name without its revision is a redirect that Valve moves
    assert re.search(r"/mash-\d+\.\d+/", s["holo_packages"]["server"])
    assert all(s["sizes"][c] > 0 for c in parts.ORDER)


def test_device_scripts_find_their_files():
    """Every repository folder a device/ script reaches through "../" (holo-qam.sh: ../src/q1qam) is one a version keeps
    (parts.py REPO): the scripts are also run by hand on the headset, from there."""
    used = set()
    for name in os.listdir(os.path.join(ROOT, "device")):
        if name.endswith(".sh"):
            with open(os.path.join(ROOT, "device", name), encoding="utf-8") as f:
                for line in f:
                    if not line.lstrip().startswith("#"):
                        used.update(re.findall(r'(?:\$D|\$\(dirname "\$0"\)|\$\{D\})/\.\./([A-Za-z0-9_-]+)(?=[/"\s]|$)', line))
    assert used, "the pattern no longer finds the device scripts' references"
    assert not used - set(parts.Context.REPO)


def test_every_component_has_a_recipe_and_a_step():
    assert set(parts.RECIPE) == set(parts.ORDER)
    assert all(callable(getattr(parts.Context, c)) for c in parts.ORDER)
    assert all(os.path.exists(os.path.join(ROOT, n)) for n in parts.Context.REPO)


SLIM = os.path.join(ROOT, "installer", "slim.txt")


def test_the_translations_that_stay():
    """Every language offered keeps its translations, with its regional variants and scripts; what no language names stays."""
    left_out = parts.slim_rules(parts.slim_patterns(SLIM))
    # (the app's own, for fun: no translations in the system)
    own = ("uwu.json", "uwuplus.json", "rudeen.json", "rudefr.json", "brainrotfr.json", "curseofra.json")
    offered = [n[:-5] for n in os.listdir(os.path.join(ROOT, "app", "lang")) if n.endswith(".json") and n not in own] + ["ar", "ms"]
    for lang in offered:
        short = lang.split("-")[0]
        for l in (short, short + "_XX", short + "@latin"):
            assert not left_out("usr/share/locale/%s/" % l), l
            assert not left_out("usr/share/locale/%s/LC_MESSAGES/kwin.mo" % l), l
            assert not left_out("usr/share/ibus/dicts/emoji-%s.dict" % l), l
            assert not left_out("usr/share/plasma/emoji/%s.dict" % l), l
        assert not left_out("usr/share/qt6/translations/qtwebengine_locales/%s.pak" % lang), lang
    for path in ("usr/share/locale/locale.alias", "usr/share/qt6/translations/qtwebengine_locales/en-US.pak",
                 "usr/share/ibus/dicts/unicode-names.dict", "usr/share/wallpapers/Next/contents/images/5120x2880.png",
                 "usr/share/i18n/locales/ca_ES", "usr/lib/libstdc++.a", "usr/share/fonts/noto-cjk/NotoSerifCJK-Thin.ttc"):
        assert not left_out(path), path
    for path in ("usr/share/locale/ca/", "usr/share/locale/ca/LC_MESSAGES/kwin.mo", "usr/share/locale/ast/x",
                 "usr/share/locale/kok/x", "usr/share/ibus/dicts/emoji-ka.dict", "usr/share/plasma/emoji/sr_Latn.dict",
                 "usr/share/qt6/translations/qtwebengine_locales/am.pak",
                 "usr/share/wallpapers/Next/contents/images_dark/7680x2160.png", "usr/lib/libQt6QmlDom.a",
                 "usr/share/samba/setup/x", "usr/lib/modules/6.1/kernel/a.ko"):
        assert left_out(path), path


def test_pacman_gets_few_patterns_during_an_install():
    """Its hooks wait for every file times every pattern: 7 minutes on "installing samba..." with the languages' (2026-12-26).
    What it leaves out is left out by the whole list too, and the languages' patterns are the only ones that wait for drop()."""
    slim = parts.slim_patterns(SLIM)
    few = parts.slim_for_pacman(slim)
    assert len(few) <= 20 < len(slim) and not [p for p in few if p.startswith("!")]
    left_out = parts.slim_rules(slim)
    assert all(left_out(p.replace("*", "x")) for p in few)
    later = [p for p in slim if p not in few and not p.startswith("!")]
    assert later == ["usr/share/locale/?*", "usr/share/ibus/dicts/emoji-*", "usr/share/plasma/emoji/?*",
                     "usr/share/qt6/translations/qtwebengine_locales/?*"]
    assert parts.slim_for_pacman(["a/*", "b/c"]) == ["a/*", "b/c"]
    with open(os.path.join(ROOT, "installer", "parts.py"), encoding="utf-8") as f:
        assert "offline_conf(f.read(), slim_for_pacman(self.slim)," in f.read()


def test_the_headset_writes_the_same_patterns_to_pacman_conf():
    """holo-update.sh expands slim.txt itself, for later package updates: the same patterns, in the same order."""
    if not shutil.which("awk"):
        pytest.skip("needs awk")
    with open(os.path.join(ROOT, "device", "holo-update.sh"), encoding="utf-8") as f:
        program = re.search(r"awk '(.*?)' \"\$S\"", f.read(), re.S).group(1)
    said = subprocess.run([shutil.which("awk"), program, SLIM], capture_output=True, text=True, check=True).stdout
    assert said.splitlines() == ["NoExtract = " + p for p in parts.slim_patterns(SLIM)]


def test_the_left_out_files_go_and_the_version_in_use_keeps_them(tmp_path):
    """An update makes the new version from the one in use by hard links (sysroot.derive), then drops from it."""
    gone = ["usr/share/locale/ca/LC_MESSAGES/a.mo", "usr/share/doc/p/README", "usr/lib/libQt6QmlLS.a"]
    stays = ["usr/share/locale/fr/LC_MESSAGES/a.mo", "usr/share/locale/locale.alias", "usr/bin/a", "etc/b"]
    old, new = tmp_path / "old", tmp_path / "new"
    for rel in gone + stays:
        for root in (old, new):
            (root / rel).parent.mkdir(parents=True, exist_ok=True)
        (old / rel).write_text("x")
        os.link(old / rel, new / rel)
    c = object.__new__(parts.Context)
    c.slim = parts.slim_patterns(SLIM)
    c.drop(str(new))
    assert all((old / r).exists() for r in gone + stays) and all((new / r).exists() for r in stays)
    assert not any((new / r).exists() for r in gone)
    assert not (new / "usr/share/locale/ca").exists() and (new / "usr/share/locale").is_dir()


def test_what_is_left_out_of_the_packages():
    slim = parts.slim_patterns(SLIM)
    assert "usr/lib/modules/*" in slim and all(p.lstrip("!").startswith("usr/") and "{" not in p for p in slim)
    assert not [p for p in slim if "licenses" in p or "include" in p or p.startswith(("usr/lib/*", "usr/share/*"))]
    # SteamVR's: what a tool or a tracking system this headset does not have needs, never a driver or a controller of ours
    without = json.load(open(os.path.join(ROOT, "installer", "sources.json"), encoding="utf-8"))["steam_frame_ota"]["steamvr_without"]
    assert all(re.match(r"drivers/cv$|tools/|resources/rendermodels/(lh_|lighthouse_|rift_camera)", p) for p in without)


def test_signature(tmp_path):
    p = tmp_path / "f"
    assert sysroot.signature(str(p)) is None
    p.write_text("x")
    a = sysroot.signature(str(p))
    p.write_text("y")
    assert sysroot.signature(str(p)) != a and a.startswith("f")


def test_the_charge_screens_font_is_not_downloaded_twice(tmp_path, monkeypatch):
    c = object.__new__(parts.Context)
    c.dl, c.dir = str(tmp_path / "dl"), str(tmp_path / "version")
    font = tmp_path / "version" / "usr" / "lib" / "quest1" / "charger.ttf"
    font.parent.mkdir(parents=True)
    (tmp_path / "dl").mkdir()
    font.write_bytes(b"font")
    c.src = {"charger_font": {"url": "u", "mirrors": [], "size": 4, "sha256": hashlib.sha256(b"font").hexdigest()}}
    asked = []
    monkeypatch.setattr(parts, "fetch_any", lambda urls, dest, *a: asked.append(urls) or dest)
    assert open(c.charger_font(), "rb").read() == b"font" and not asked
    font.write_bytes(b"another")  # a new one is asked for: downloaded
    c.charger_font()
    assert asked == [["u"]]


def test_the_sense_controllers_models(tmp_path, monkeypatch):
    """Unpacked where holo-steamvr.sh links them from, taken from the version before at the next update, and an install without them goes on."""
    b, name = io.BytesIO(), "playstation_vr2_sense_left"
    with zipfile.ZipFile(b, "w") as z:
        z.writestr("top/%s/%s.json" % (name, name), "{}")
    c = object.__new__(parts.Context)
    c.dl, c.dir = str(tmp_path), str(tmp_path / "version")
    c.src = {"sense_models": {"url": "u", "mirrors": [], "size": 1, "sha256": hashlib.sha256(b.getvalue()).hexdigest()}}
    asked = []

    def fetch(urls, dest, *a):
        asked.append(urls)
        with open(dest, "wb") as f:
            f.write(b.getvalue())
        return dest
    monkeypatch.setattr(parts, "fetch_any", fetch)
    for _ in range(2):
        c.put_sense_models(c.sense_models(), c.dir)
        assert os.path.isfile(os.path.join(c.dir, "usr/lib/quest1/rendermodels", name, name + ".json")) and asked == [["u"]]
    with open(os.path.join(ROOT, "device", "holo-steamvr.sh"), encoding="utf-8") as f:
        assert "from=/usr/lib/quest1/rendermodels/$n\n" in f.read()

    def gone(*a):
        raise q1net.Error("404")
    monkeypatch.setattr(parts, "fetch_any", gone)
    c.dir = str(tmp_path / "another")
    assert c.sense_models() is None


def test_the_frames_performance_overlay(tmp_path, monkeypatch):
    """Taken out of the Frame's image, each file checked; from the version before at the next update, the image not opened; another file than the
    pinned one, or a server that is away: an install without it."""
    files = {"/usr/bin/mangoapp": b"program", "/usr/lib/libfmt.so.12.1.0": b"library"}

    class Image:
        read_file = staticmethod(files.__getitem__)
    opened = []

    @contextlib.contextmanager
    def image(*a, **kw):
        opened.append(1)
        yield Image, None
    monkeypatch.setattr(parts, "frame_image", image)
    c = object.__new__(parts.Context)
    c.dl, c.dir = str(tmp_path / "dl"), str(tmp_path / "version")
    c.src = {"steam_frame_ota": {}, "frame_hud": {"files": [
        {"to": n, "from": f[1:], "size": len(files[f]), "sha256": hashlib.sha256(files[f]).hexdigest()}
        for n, f in (("mangoapp", "/usr/bin/mangoapp"), ("lib/libfmt.so.12", "/usr/lib/libfmt.so.12.1.0"))]}}
    parts.put_frame_hud(c.hud(), c.dir)
    there = tmp_path / "version/usr/lib/quest1/mangoapp"
    assert (there / "mangoapp").read_bytes() == b"program" and (there / "lib/libfmt.so.12").read_bytes() == b"library" and opened == [1]
    assert "frame_hud" not in parts.missing(c.dir)
    parts.rmtree(c.dl)
    assert os.path.isfile(os.path.join(c.hud(), "mangoapp")) and opened == [1]
    parts.rmtree(c.dl)
    files["/usr/lib/libfmt.so.12.1.0"] = b"another"
    c.dir = str(tmp_path / "nothing")
    assert c.hud() is None and opened == [1, 1]
    monkeypatch.setattr(parts, "frame_image", lambda *a, **kw: (_ for _ in ()).throw(q1net.Error("503")))
    assert c.hud() is None


def test_the_daily_check_takes_whole_files(tmp_path, monkeypatch, capsys):
    """A server that gives the right size and another file (a page that says no) is found out, and one good address of two is a warning."""
    monkeypatch.syspath_prepend(os.path.join(ROOT, "tools", "ci"))
    import sources_check
    good, page = tmp_path / "good", tmp_path / "page"
    good.write_bytes(b"model")
    page.write_bytes(b"quota")
    s = {"url": page.as_uri(), "mirrors": [good.as_uri()], "size": 5, "sha256": hashlib.sha256(b"model").hexdigest()}
    assert "1 of 2" in sources_check.small_file(s) and "one address of 2" in capsys.readouterr().out
    with pytest.raises(q1net.Error):
        sources_check.small_file(dict(s, mirrors=[]))
    assert {k for k, f in sources_check.CHECKS.items() if f is sources_check.small_file} == {k for k, _ in parts.LATER} - {"frame_hud"}


def test_steams_packages_and_an_interruption(tmp_path, monkeypatch):
    """Downloaded ahead of the one that is unpacked; one that cannot be had stops the step, and the next run takes up from there."""
    monkeypatch.setattr(sysroot, "run", lambda *a, **k: None)
    monkeypatch.setattr(os, "sync", lambda: None, raising=False)
    files, text = {}, '"arm"\n{\n"version" "5"\n'
    for n in range(8):
        b = io.BytesIO()
        with zipfile.ZipFile(b, "w") as z:
            z.writestr("dir/file%d" % n, b"%d" % n * 5000)
        files["/p%d.zip" % n] = b.getvalue()
        text += '"p%d"\n{\n"file" "p%d.zip"\n"size" "%d"\n"sha2" "%s"\n}\n' % (n, n, len(b.getvalue()),
                                                                              hashlib.sha256(b.getvalue()).hexdigest())
    files["/chan"] = (text + "}\n").encode()
    missing = files.pop("/p5.zip")
    c = parts.Context.__new__(parts.Context)
    c.sr = type("Sr", (), {"work": str(tmp_path / "work"), "p": lambda self, *a: str(tmp_path.joinpath(*a))})()
    (tmp_path / "work").mkdir()
    steam = tmp_path / "home" / "steamos" / ".local" / "share" / "Steam"
    with Server(files) as s:
        c.src = {"steam_client": {"cdn": s.url + "/", "channel": "chan"}}
        with pytest.raises(q1net.Error):
            c.steam(q1net.Progress("steam"))
        assert (steam / "dir" / "file4").exists() and not (steam / "dir" / "file6").exists()
        s.files["/p5.zip"], s.log[:] = missing, []
        prog = q1net.Progress("steam")
        c.steam(prog)
        assert "/p5.zip" in [p for p, _ in s.log] and "/p0.zip" not in [p for p, _ in s.log]
    assert [(steam / "dir" / ("file%d" % n)).read_bytes() for n in range(8)] == [b"%d" % n * 5000 for n in range(8)]
    assert prog.done == prog.total and (steam / "package" / "chan.manifest").exists()


def test_pacman_share():
    """The step pkgs moves as pacman unpacks: the lines as the installer's log had them (2026-12-23), without a count. The
    count that was looked for never came, and the bar stood still for 80 s."""
    class Bar:
        done = 0

        def add(self, n):
            assert n >= 0
            self.done += n
    bar = Bar()
    line = parts.pacman_share(bar, 1000, {"glibc": 600, "perl": 100, "samba": 300})
    seen = []
    for text in ("checking keyring...", "installing glibc...", "Optional dependencies for glibc", "installing perl...",
                 "installing samba...", ":: Running post-transaction hooks...", "( 1/2) Creating system user accounts...",
                 "  Skipped: Running in chroot.", "( 2/2) Updating the MIME type database..."):
        line(text)
        seen.append(bar.done)
    # a package counts once it is done: nothing for glibc while it unpacks, nothing for samba before the hooks
    assert seen == [0, 0, 0, 450, 525, 750, 875, 875, 1000]

