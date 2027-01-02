"""Encore (src/encore) and its engine (src/questgames), docs/quest-games.md: the engine's download and assembly against a made-up
release, the sign-in address's way back, the words, the refusals, and that the folder of the engine still says what it is made of."""
import errno
import hashlib
import importlib.util
import io
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import tarfile
import threading
import time
import zipfile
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
    shutil.copy(ENCORE / m.API, tmp_path / "lib")
    return m


def java_half():
    """A Java half with an empty class Window, as javac writes one without a constructor, and a file beside it."""
    pool = b"".join(b"\x01" + struct.pack(">H", len(t)) + t for t in (b"android/view/Window", b"java/lang/Object"))
    window = (b"\xca\xfe\xba\xbe" + struct.pack(">HHH", 0, 65, 7) + pool + b"\x07\0\x01\x07\0\x02" + b"\x05" + bytes(8)
              + struct.pack(">HHHHHHH", 0x21, 3, 4, 0, 0, 0, 0))
    raw = io.BytesIO()
    with zipfile.ZipFile(raw, "w") as z:
        z.writestr("android/view/Window.class", window)
        z.writestr("NOTICE", b"theirs")
    return raw.getvalue()


FILES = {"java/jdk/lib/server/libjvm.so": b"jvm", "java/jdk/bin/java": b"java", "venture-framework.jar": java_half(),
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
    # the games are made ready again for the new Java half, by a program that nothing waits for
    run = tmp_path / "lib/encore-run"
    run.write_text('#!/bin/sh\necho "$@" > "%s"\n' % (tmp_path / "ran"))
    run.chmod(0o755)
    (tmp_path / "lib/encore-cli").write_bytes(b"newer still")
    assert setup.main(["check"]) == 0
    until = time.monotonic() + 10
    while not ((tmp_path / "ran").exists() and (tmp_path / "ran").read_text()) and time.monotonic() < until:
        time.sleep(0.02)
    assert (tmp_path / "ran").read_text() == "prepare\n"
    # as the headset starts: the same without Encore's window, and the games are made ready once Steam is open
    (tmp_path / "lib/encore-cli").write_bytes(b"newest")
    became = []
    with monkeypatch.context() as c:
        assert setup.READY_AFTER_S > 60
        c.setattr(setup, "READY_AFTER_S", 0)
        c.setattr(setup, "make_ready", lambda: became.append((engine / "encore-cli").read_bytes()))
        for _ in range(2):  # and nothing at the next one
            assert setup.main(["renew"]) == 0 and became == [b"newest"]
    assert len(asked) == 1
    # before that, Java's archive of classes. The release's java is no program here: without the archive all goes on
    assert not (engine / setup.SHARED).exists() and not (engine / (setup.SHARED + ".new")).exists()
    assert setup.main(["remove"]) == 0 and not engine.exists()
    assert setup.main(["renew"]) == 0 and not engine.exists()  # Encore was never opened: nothing is downloaded by itself


@posix
def test_venture_s_java_half_gets_what_it_lacks(setup, tmp_path, monkeypatch, capsys):
    """Jurassic World ended on NoSuchMethodError: Window.setSustainedPerformanceMode (#212)."""
    _, asked = release(setup, monkeypatch, tmp_path)
    assert setup.main(["get"]) == 0
    jar, own = Path(setup.ENGINE, setup.FRAMEWORK), Path(setup.DATA, "engine/venture-" + setup.VERSION, setup.FRAMEWORK)
    with zipfile.ZipFile(jar) as z:
        assert z.testzip() is None and z.namelist().count("android/view/Window.class") == 1 and "android/view/animation/AnimationSet.class" in z.namelist()
        assert b"setSustainedPerformanceMode" in z.read("android/view/Window.class") and z.read("NOTICE") == b"theirs"
    assert own.read_bytes() == FILES["venture-framework.jar"]  # the release's own file stays as it came
    # an engine put together before this: again, with nothing to download
    Path(setup.ENGINE, "encore.stamp").write_text("%s %s\n" % (setup.VERSION, "0" * 64))
    shutil.copy(own, jar)
    assert setup.main(["check"]) == 0 and len(asked) == 1 and jar.read_bytes() != own.read_bytes()


def jdk():
    """The java and javac of one JDK, 21 or newer as the engine's own, whose classes these are. GitHub's machines have a java older than their javac."""
    where = Path(shutil.which("javac") or "").resolve().parent
    java = shutil.which("java", path=str(where))
    said = java and subprocess.run([java, "-version"], capture_output=True, text=True, timeout=60).stderr
    version = re.search(r'version "(\d+)', said or "")
    return where if version and int(version[1]) >= 21 else None


@pytest.mark.skipif(not jdk(), reason="needs a JDK, 21 or newer")
def test_java_runs_the_added_methods(setup, tmp_path):
    """A class of javac's with what a constant pool can hold, through a jar and Java's own verifier."""
    def java(tool, *args):
        r = subprocess.run([str(jdk() / tool), *args], cwd=tmp_path, capture_output=True, text=True, timeout=120)
        return r.returncode, r.stdout + r.stderr

    # what a class that is there lacks, then classes that are not there: their names, what they come from, and a use of them
    added = {"set(JZ[Landroid/view/Window;D)V": "void set(long a, boolean b, Window[] c, double d)", "yes()Z": "boolean yes()", "n(I)I": "int n(int a)",
             "j()J": "long j()", "f()F": "float f()", "d()D": "double d()", "text()Ljava/lang/String;": "String text()", "all()[I": "int[] all()",
             "of(Landroid/view/Window;J)I+": "static int of(Window w, long a)", "sum(I)J": "long sum(int x)", "above()I": "int above()"}
    (tmp_path / "lib" / setup.API).write_text("# made up\nandroid/view/Window\n" + "".join(" %s\n" % m for m in added) + """ count J
 last Landroid/view/Window;+
android/view/Gone
 x()V
android/view/Anim class android/view/Above android/view/Kind$Heard
 <init>(Landroid/view/Window;J)V
 <init>(Z)V
 clone()Landroid/view/Anim;
 name Ljava/lang/String;
android/view/Set class android/view/Anim
 <init>(I)V
 size()I
android/view/Kind enum java/lang/Enum
 BIG Landroid/view/Kind;+
 values()[Landroid/view/Kind;+
android/view/Kind$Heard interface
 heard(Landroid/view/Anim;D)V-
 more()Z
android/view/Bare class java/lang/Object
""")
    body = """package android.view; public class Window extends Above { public static final long A = 1L << 40; double b = 2.5; float c = 3f;
        public long sum(int x) { Runnable r = () -> b++; r.run(); return A + x + (long) b; } public void flags(boolean on) {} %s }"""
    (tmp_path / "Above.java").write_text("package android.view; public class Above { public int above() { return 5; } }")
    (tmp_path / "Game.java").write_text("""public class Game extends android.view.Window { public static void main(String[] a) { var w = new Game();
        w.set(1, true, null, 2.0); System.out.println(w.yes() + " " + w.n(7) + w.j() + w.f() + w.d() + w.text() + w.all() + android.view.Window.of(w, 3)
        + " " + w.above() + " " + (w.sum(1) - A) + " " + android.view.Window.class.getDeclaredMethods().length);
        var s = new android.view.Set(3) { public void heard(android.view.Anim a, double d) { System.out.print("heard "); } };
        android.view.Kind.Heard h = s; h.heard(s, 1.5); w.count = 1L << 33; new android.view.Bare();
        System.out.println(s.size() + s.above() + " " + h.more() + s.name + android.view.Kind.BIG + android.view.Kind.values() + s.clone()
        + android.view.Window.last + w.count + (android.view.Bare.class.getSuperclass() == Object.class)); } }""")
    # the same for javac, which has them of another make (--release: as old as the engine's own half)
    (tmp_path / "Anim.java").write_text("""package android.view; public abstract class Anim extends Above implements Kind.Heard { public String name;
        public Anim(boolean a) {} public Anim(Window w, long a) {} public Anim clone() { return null; } }""")
    (tmp_path / "Set.java").write_text("package android.view; public abstract class Set extends Anim { public Set(int a) { super(true); } public int size() { return 9; } }")
    (tmp_path / "Kind.java").write_text("package android.view; public enum Kind { BIG; public interface Heard { void heard(Anim a, double d); default boolean more() { return true; } } }")
    (tmp_path / "Bare.java").write_text("package android.view; public class Bare {}")
    window = tmp_path / "Window.java"
    fields = "public long count; public static Window last = new Window(); "
    window.write_text(body % (fields + " ".join("public %s { throw null; }" % m for m in added.values() if "sum(" not in m)))
    assert java("javac", "--release", "11", "-d", "out", "Above.java", "Window.java", "Anim.java", "Set.java", "Kind.java", "Bare.java", "Game.java") == (0, "")
    window.write_text(body % "")
    assert java("javac", "--release", "11", "-d", "without", "Above.java", "Window.java")[0] == 0
    jar = tmp_path / "half.jar"
    with zipfile.ZipFile(jar, "w") as z:
        for name in ("Window", "Above"):
            z.write(tmp_path / "without/android/view" / (name + ".class"), "android/view/%s.class" % name)
    shutil.rmtree(tmp_path / "out/android")
    run = ["java", "-Xverify:all", "-cp", "half.jar" + os.pathsep + "out", "Game"]
    assert "NoClassDefFoundError" in java(*run)[1]
    setup.complete(str(jar))
    # what the class or the one above it has already is not hidden by an empty one: 5, 4, and 9 added to the 3 of javac's
    assert java(*run) == (0, "false 000.00.0nullnull0 5 4 12\nheard 5 falsenullnullnullnullnull8589934592true\n")
    before = jar.read_bytes()
    setup.complete(str(jar))
    assert jar.read_bytes() == before


@pytest.mark.skipif(not jdk(), reason="needs a JDK, 21 or newer")
def test_a_game_gets_the_object_of_its_opengl_context(setup, tmp_path):
    """Godot's copy of Android's GLSurfaceView takes no null for it: VR Warmup ended there."""
    def java(tool, *args):
        r = subprocess.run([str(jdk() / tool), *args], cwd=tmp_path, capture_output=True, text=True, timeout=120)
        return r.returncode, r.stdout + r.stderr

    gl = "javax/microedition/khronos/opengles"
    (tmp_path / gl).mkdir(parents=True)
    (tmp_path / "javax/microedition/khronos/egl").mkdir()
    (tmp_path / gl / "GL.java").write_text("package %s; public interface GL {}" % gl.replace("/", "."))
    (tmp_path / gl / "GL10.java").write_text("package %s; public interface GL10 extends GL { int GL_ONE = 1; void glClear(int a); int glGetError(); String glGetString(int a); }" % gl.replace("/", "."))
    (tmp_path / gl / "GL11.java").write_text("package %s; public interface GL11 extends GL10 { void glClear(int a); boolean glIsTexture(int a); }" % gl.replace("/", "."))
    (tmp_path / "javax/microedition/khronos/egl/EGLContext.java").write_text("""package javax.microedition.khronos.egl; import javax.microedition.khronos.opengles.GL;
        public class EGLContext { final long handle = 1L << 40; public static Object getEGL() { return "egl"; } public GL getGL() { return null; }
        public boolean equals(Object o) { return o instanceof EGLContext && ((EGLContext) o).handle == handle; } public int hashCode() { return 7; } }""")
    (tmp_path / "Game.java").write_text("""import javax.microedition.khronos.opengles.*; public class Game { public static void main(String[] a) {
        var c = new javax.microedition.khronos.egl.EGLContext(); GL10 gl = (GL10) c.getGL(); if (gl == null) { System.out.println("none"); return; }
        gl.glClear(1); System.out.println(gl.glGetError() + gl.glGetString(3) + ((GL11) gl).glIsTexture(2) + c.getEGL() + c.equals(c) + c.hashCode()); } }""")
    assert java("javac", "--release", "11", "-d", "out", "Game.java", "%s/GL11.java" % gl) == (0, "")
    jar = tmp_path / "half.jar"
    with zipfile.ZipFile(jar, "w") as z:
        for f in sorted((tmp_path / "out/javax").rglob("*.class")):
            z.write(f, f.relative_to(tmp_path / "out").as_posix())
    shutil.rmtree(tmp_path / "out/javax")
    run = ["java", "-Xverify:all", "-cp", "half.jar" + os.pathsep + "out", "Game"]
    assert java(*run) == (0, "none\n")
    setup.with_gl(str(jar))
    assert java(*run) == (0, "0nullfalseegltrue7\n")
    before = jar.read_bytes()
    setup.with_gl(str(jar))
    assert jar.read_bytes() == before


@pytest.mark.skipif(not jdk(), reason="needs a JDK, 21 or newer")
def test_the_engine_takes_over_the_certificates_of_a_start(setup, tmp_path):
    """The method that writes them has another name, by which the engine calls it (encore/trust_roots.h), and a native one stands in its place."""
    def java(tool, *args):
        r = subprocess.run([str(jdk() / tool), *args], cwd=tmp_path, capture_output=True, text=True, timeout=120)
        return r.returncode, r.stdout + r.stderr

    name, kind = setup.TRUST
    (tmp_path / "RuntimeEnvironment.java").write_text("""package com.venture.runtime; public final class RuntimeEnvironment { static final long A = 1L << 40;
        static int before(int a) { return a + 1; } public static void configure() { %s(new RuntimeEnvironment()); System.out.println("configured"); }
        private static void %s(RuntimeEnvironment e) { try { System.out.println("written " + before(1) + (e != null) + A); } finally { before(2); } }
        static int after() { return 3; } }""" % (name, name))
    (tmp_path / "Game.java").write_text("""public class Game { public static void main(String[] a) throws Exception { var c = com.venture.runtime.RuntimeEnvironment.class;
        if (a.length == 0) { com.venture.runtime.RuntimeEnvironment.configure(); return; }
        try { com.venture.runtime.RuntimeEnvironment.configure(); } catch (UnsatisfiedLinkError e) { System.out.println("the engine's"); }
        var m = c.getDeclaredMethod(a[0], c); m.setAccessible(true); m.invoke(null, new Object[] {null}); } }""")
    assert java("javac", "--release", "11", "-d", "out", "RuntimeEnvironment.java", "Game.java") == (0, "")
    jar, inside = tmp_path / "half.jar", setup.RUNTIME + ".class"
    with zipfile.ZipFile(jar, "w") as z:
        z.write(tmp_path / "out" / inside, inside)
    (tmp_path / "out" / inside).unlink()
    run = ["java", "-Xverify:all", "-cp", "half.jar" + os.pathsep + "out", "Game"]
    assert java(*run) == (0, "written 2true1099511627776\nconfigured\n")
    setup.with_trust(str(jar))
    assert java(*run, setup.ONCE) == (0, "the engine's\nwritten 2false1099511627776\n")
    before = jar.read_bytes()
    setup.with_trust(str(jar))
    assert jar.read_bytes() == before
    # the engine's own half of it speaks of the same two
    ours = (Path(ROOT) / "src/questgames/files/src/encore/trust_roots.h").read_text(encoding="utf-8")
    assert all('"%s"' % word in ours for word in (name, kind, setup.ONCE))


@posix
@pytest.mark.skipif(not jdk(), reason="needs a JDK, 21 or newer")
def test_java_has_an_archive_of_the_classes_of_a_start(setup, tmp_path):
    """Java takes the classes of its own and of the engine's Java half from it, for those very files and as they are named there."""
    engine, seen = Path(setup.ENGINE), tmp_path / "Half.java"
    (engine / setup.SHARED).parent.mkdir(parents=True)
    (engine / "java/jdk/bin").mkdir()
    (engine / "java/jdk/bin/java").symlink_to(jdk() / "java")
    seen.write_text("public class Half { public static void main(String[] a) { System.out.println(new java.util.concurrent.ConcurrentSkipListMap<>()); } }")
    subprocess.run([str(jdk() / "javac"), "-d", tmp_path / "out", seen], check=True, timeout=120)
    for name in (setup.FRAMEWORK, "venture-java-bridge.jar"):
        with zipfile.ZipFile(engine / name, "w") as z:
            z.write(tmp_path / "out/Half.class", "Half.class" if name == setup.FRAMEWORK else "Other.class")
    (tmp_path / "lib" / setup.CLASSES).write_text((ENCORE / setup.CLASSES).read_text(encoding="ascii") + "Half\nnot/There\n")
    setup.share_classes()
    shared = engine / setup.SHARED
    assert shared.stat().st_size > 1 << 20 and not (engine / (setup.SHARED + ".new")).exists()
    path = os.pathsep.join(str(engine / name) for name in (setup.FRAMEWORK, "venture-java-bridge.jar"))

    def start():
        r = subprocess.run([str(jdk() / "java"), "-XX:+UseSerialGC", "-XX:SharedArchiveFile=%s" % shared, "-Xlog:class+load", "-cp", path, "Half"], capture_output=True, text=True, timeout=60)
        assert r.returncode == 0 and "{}" in r.stdout
        return re.search(r" Half source: (.*)", r.stdout)[1]

    assert "shared objects file" in start()
    with zipfile.ZipFile(engine / setup.FRAMEWORK, "a") as z:  # another Java half
        z.writestr("more", "x")
    assert "shared objects file" not in start()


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


def test_the_app_finds_steams_command_when_steam_starts_it():
    """Steam's own PATH ends at /usr/bin; the `steam` that opens Meta's page is in /usr/local/bin (2026-12-24: no page came)."""
    sh = (ENCORE / "encore").read_text(encoding="utf-8")
    assert sh.index('export PATH="/usr/local/bin:$PATH"') < sh.index('case "$1"') < sh.index('exec "$L/encore-app"')


def test_the_page_of_the_sign_in_is_shown_then_encore_again(setup, monkeypatch, capsys):
    calls = []
    monkeypatch.setattr(setup.subprocess, "Popen", lambda args, **k: calls.append(args[0]))
    monkeypatch.setattr(setup, "in_front", lambda *w: calls.append(w))
    monkeypatch.setattr(setup, "watch_steam", lambda give: None)
    monkeypatch.setattr(setup, "listen", lambda give: give("oculus://x?token=a"))
    monkeypatch.setattr(setup.sys, "stdin", type("In", (), {"buffer": type("B", (), {"read": staticmethod(lambda: b"")})}))
    setup.browse("https://auth.meta.com/x")
    assert calls == ["steam", ("steam",), ("app", "Encore")]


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
        elif "strays" in op:
            for n in [n for n, (name, _) in self.library.items() if name == 'encore"' and n not in op["strays"]]:
                del self.library[n]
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


def test_a_removed_entry_takes_its_pictures_in_steams_folder_with_it(setup, monkeypatch, tmp_path):
    """Steam's RemoveShortcut leaves them (seen on the headset, 2027-01-01). Another entry's stay."""
    grid = tmp_path / "steam/userdata/123/config/grid"
    grid.mkdir(parents=True)
    gone = ["7.png", "7p.png", "7_hero.png", "7_logo.png", "7_icon.jpg", "7.json"]
    kept = ["77.png", "77p.png", "17_hero.png", "7_own.png"]
    for name in gone + kept:
        (grid / name).write_bytes(b"x")
    monkeypatch.setattr(setup, "STEAM", str(tmp_path / "steam"))
    setup.drop_pictures(7)
    assert sorted(p.name for p in grid.iterdir()) == sorted(kept)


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


def test_an_entry_that_steam_did_not_keep_is_not_noted(setup):
    state, answers = {}, [{"lost": True}, {"id": 7}]
    assert list(setup.follow({"app": {"name": "Encore"}}, state, lambda **op: answers.pop(0), None)) == [] and state == {}
    list(setup.follow({"app": {"name": "Encore"}}, state, lambda **op: answers.pop(0), None))
    assert state == {"app": 7}


def steams_page(setup, late, ops, first=()):
    """What JS above does in Steam's page, in node: a Steam that has the entries `late` ms after it was asked. (answers, entries left)"""
    node = shutil.which("node")
    if not node:
        pytest.skip("no node")
    script = """
// a clock of its own: the next timer runs as soon as nothing else has anything to do, however slow this PC is
let now = 0; const timers = []; globalThis.setTimeout = (f, ms) => { timers.push([now + ms, timers.length, f]); };
const turn = () => { timers.sort((a, b) => a[0] - b[0] || a[1] - b[1]); const t = timers.shift(); if (t) { now = t[0]; t[2](); setImmediate(turn); } };
const list = new Map(%s.map((a) => [a.appid, a])); let n = 100;
globalThis.window = globalThis; globalThis.appStore = {get allApps() { return [...list.values()]; }, GetAppOverviewByAppID: (id) => list.get(id) || null};
const set = (k) => async (id, v) => { if (list.has(id)) list.get(id)[k] = v; };
globalThis.SteamClient = {Apps: {
  AddShortcut: async () => { const id = ++n; setTimeout(() => list.set(id, {appid: id, display_name: 'encore"'}), %d); return id; },
  RemoveShortcut: async (id) => { list.delete(id); },
  SetShortcutName: set("display_name"), SetShortcutExe: set("exe"), SetShortcutStartDir: set("dir"), SetAppLaunchOptions: set("args")}};
(async () => { const said = []; for (const op of %s) said.push(await eval(%s.replace("%%s", () => JSON.stringify(op))));
  console.log(JSON.stringify([said, [...list.values()].map((a) => a.display_name)])); })();
setImmediate(turn);
""" % (json.dumps(list(first)), late, json.dumps(ops), json.dumps(setup.JS))
    r = subprocess.run([node, "-e", script], capture_output=True, text=True, timeout=30)
    assert r.returncode == 0, r.stderr
    return json.loads(r.stdout)


def test_a_busy_steam_gets_one_entry_with_its_name(setup):
    """Worn, 2026-12-27: two Encore in the library, one of them named after the program's path. Steam had made it after we gave it up."""
    add = {"name": "Encore", "exe": '"/usr/local/bin/encore"', "dir": "/", "args": ""}
    for late in (0, 3000, 15000):
        said, names = steams_page(setup, late, [add])
        assert said == [{"id": 101}] and names == ["Encore"], late
    assert steams_page(setup, 60000, [add])[0] == [{"lost": True}]


def test_an_entry_that_came_too_late_goes(setup):
    first = [{"appid": 1, "display_name": "Encore"}, {"appid": 2, "display_name": 'encore"'}, {"appid": 3, "display_name": "Half-Life"},
             {"appid": 4, "display_name": 'encore"'}]
    said, names = steams_page(setup, 0, [{"strays": [1, 4]}], first)
    assert said == [{"ok": True, "removed": 1}] and names == ["Encore", "Half-Life", 'encore"']  # 4 is noted: ours, and in use


def account(setup, monkeypatch, tmp_path, signed_in=True, shortcuts=True):
    steam = tmp_path / "steam"
    (steam / "config").mkdir(parents=True, exist_ok=True)
    (steam / "userdata/1/config").mkdir(parents=True, exist_ok=True)
    if signed_in:
        (steam / "config/loginusers.vdf").write_text('"users" { "1" { "AccountName" "x" } }')
    if shortcuts:
        (steam / "userdata/1/config/shortcuts.vdf").write_bytes(b"\0shortcuts\0\x08\x08")
    monkeypatch.setattr(setup, "STEAM", str(steam))


@pytest.mark.skipif(sys.platform == "win32", reason="fcntl")
def test_encores_entry_waits_for_an_account_and_a_lost_one_comes_back(setup, monkeypatch, tmp_path):
    """2026-12-26: added at an installation's first start, before anybody had signed in. Steam kept nothing, and it was noted as added."""
    steam = Steam()
    monkeypatch.setattr(setup, "steam_library", lambda: steam)
    monkeypatch.setattr(setup, "installed", lambda: {})
    monkeypatch.setattr(setup, "dress", lambda want, state, ask: None)
    monkeypatch.setattr(setup, "register", lambda want, state: None)
    account(setup, monkeypatch, tmp_path, signed_in=False, shortcuts=False)
    with pytest.raises(setup.Refused):
        setup.entries(0)
    assert not steam.library and not os.path.exists(setup.STATE)
    # one of before this: noted, and no account ever had a list
    Path(setup.STATE).write_text('{"app": 2467191556}')
    account(setup, monkeypatch, tmp_path, shortcuts=False)
    setup.entries(0)
    assert [n for n, _ in steam.library.values()] == ["Encore"]
    # taken out by hand: the list is there, and it stays out
    account(setup, monkeypatch, tmp_path)
    steam.library.clear()
    setup.entries(0)
    assert not steam.library


@pytest.mark.skipif(sys.platform == "win32", reason="fcntl")
def test_no_entry_waits_for_a_picture(setup, monkeypatch, capsys, tmp_path):
    import fcntl
    steam, order = Steam(), []
    account(setup, monkeypatch, tmp_path)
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
                                           ('{"error":"cancelled","text":""}', None),
                                           ("'; exit 127 #", "10001 stopped")])  # it died without a word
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


@posix
def test_a_cut_download_keeps_what_came_and_a_full_disk_is_named(setup, tmp_path, monkeypatch, capsys):
    data, asked = release(setup, monkeypatch, tmp_path)
    whole = setup.urllib.request.urlopen

    def cut(request, timeout):  # the connection closes halfway: http.client says only that there is no more
        a = whole(request, timeout)
        a.truncate(len(data) // 2)
        return a

    monkeypatch.setattr(setup.urllib.request, "urlopen", cut)
    assert setup.main(["get"]) == 1 and said(capsys)[-1]["error"] == "offline"
    assert Path(setup.DATA, "engine", "venture.part").stat().st_size == len(data) // 2
    monkeypatch.setattr(setup.urllib.request, "urlopen", whole)
    assert setup.main(["get"]) == 0 and asked[-1].get_header("Range") == "bytes=%d-" % (len(data) // 2)
    setup.main(["remove"])

    def full(*a):
        raise OSError(errno.ENOSPC, "No space left on device")

    monkeypatch.setattr(setup, "download", full)
    assert setup.main(["get"]) == 1 and said(capsys)[-1]["error"] == "space"


# what only main.cpp and picture.cpp do, in a program that takes their place: no window, no X server
HARNESS = r"""
#define main encore_main
#include "main.cpp"
#undef main
#include <cassert>
int main(int, char **argv)
{
	const std::string dir = argv[1];
	// pictures that did not come (no network) are asked for again once Meta gave new addresses
	Covers c;
	c.folder = dir + "/art";
	Game g;
	g.id = "10001";
	auto look = [&] {
		do
			c.begin(), c.get(g, 300);
		while (c.next());
		while (c.cli.pid && c.cli.read_lines([&](const std::string &s) { c.line(Json::parse(s)); })) {
		}
	};
	look(), look();
	c.due(), look();
	// while a game runs only the pictures of its page stay
	Game other;
	other.id = "10002";
	c.begin(), c.get(other, 300), c.next();
	assert(c.all.size() == 2);
	c.kept = 0;
	c.begin(), c.get(g, 300), c.next();
	assert(c.all.size() == 1 && c.all.begin()->first.first == "10001");
	c.cli.stop();
	// no room for a picture of Steam's: said, so that it is drawn again another time
	const std::string to = dir + "/to";
	assert(art("Paper Lanterns", "", to) == 0);
	unlink((to + "/portrait.jpg").c_str());
	assert(!symlink("/dev/full", (to + "/portrait.jpg").c_str()));
	assert(art("Paper Lanterns", "", to) == 1);
	// something turns on the page for as long as it waits, and nothing does after: idle costs nothing
	Model m;
	View v;
	cairo_surface_t *screen = cairo_image_surface_create(CAIRO_FORMAT_RGB24, 1280, 800);
	cairo_t *cr = cairo_create(screen);
	auto spins = [&] { return v.draw(cr, 1280, 800, m), !v.spins.empty(); };
	auto say = [&](const char *line) { m.line(Json::parse(line)); return m.ended(); };
	m.start();
	assert(spins());
	say(R"({"ok":true})");
	say(R"({"ok":true,"account":"A","installed":[]})");
	assert(spins()); // an empty library on its way
	say(R"({"ok":true,"games":[{"id":"1","name":"One"}]})");
	assert(!spins());
	m.refresh();
	assert(spins()); // and over games that are there already
	say(R"({"ok":true,"games":[{"id":"1","name":"One"}]})");
	m.open(0);
	assert(spins());
	say(R"({"error":"offline"})");
	assert(!spins());
	cairo_destroy(cr);
	cairo_surface_destroy(screen);
	puts("ok");
}
"""


@posix
def test_pictures_are_asked_again_and_a_full_disk_is_no_picture(tmp_path):
    packages = ["cairo", "cairo-xlib", "pangocairo", "x11", "libwebp", "libturbojpeg"]
    flags = shutil.which("pkg-config") and subprocess.run(["pkg-config", "--cflags", "--libs", *packages], capture_output=True, text=True)
    if not flags or flags.returncode:
        pytest.skip("the headers of cairo, pango, X11, WebP and turbojpeg")
    (tmp_path / "harness.cpp").write_text(HARNESS)
    subprocess.run(["g++", "-std=c++17", "-I", str(ENCORE), "-o", str(tmp_path / "h"), str(tmp_path / "harness.cpp"),
                    str(ENCORE / "view.cpp"), str(ENCORE / "picture.cpp"), *flags.stdout.split()], check=True, timeout=600)
    (tmp_path / "encore-run").write_text("#!/bin/sh\nwhile read -r id; do echo \"$id\" >>%s/asked; echo '{\"looked\":\"1\"}'; done\n" % tmp_path)
    (tmp_path / "encore-run").chmod(0o755)
    (tmp_path / "art").mkdir()
    (tmp_path / "to").mkdir()
    subprocess.run([str(tmp_path / "h"), str(tmp_path)], check=True, timeout=60, env=dict(os.environ, ENCORE_LIB=str(tmp_path)))
    assert (tmp_path / "asked").read_text().split()[:2] == ["10001", "10001"]


# as a window manager or the dashboard closes a window
CLOSE = r"""
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <string.h>
int main(void)
{
	Display *d = XOpenDisplay(0);
	Window root, parent, *all;
	unsigned n = 0;
	if (!d || !XQueryTree(d, DefaultRootWindow(d), &root, &parent, &all, &n))
		return 2;
	for (unsigned i = 0; i < n; i++) {
		char *name = 0;
		if (!XFetchName(d, all[i], &name) || !name || strcmp(name, "Encore"))
			continue;
		XEvent e = {0};
		e.type = ClientMessage, e.xclient.window = all[i], e.xclient.format = 32;
		e.xclient.message_type = XInternAtom(d, "WM_PROTOCOLS", 0);
		e.xclient.data.l[0] = XInternAtom(d, "WM_DELETE_WINDOW", 0);
		XSendEvent(d, all[i], False, 0, &e);
		XCloseDisplay(d);
		return 0;
	}
	return 1;
}
"""


@posix
def test_closing_the_window_ends_the_app_with_nothing_else_to_wake_it(tmp_path):
    packages = ["cairo", "cairo-xlib", "pangocairo", "x11", "libwebp", "libturbojpeg"]
    flags = shutil.which("pkg-config") and subprocess.run(["pkg-config", "--cflags", "--libs", *packages], capture_output=True, text=True)
    if not flags or flags.returncode or not shutil.which("Xvfb"):
        pytest.skip("Xvfb and the headers of cairo, pango, X11, WebP and turbojpeg")
    (tmp_path / "close.c").write_text(CLOSE)
    subprocess.run(["gcc", "-o", str(tmp_path / "close"), str(tmp_path / "close.c"), "-lX11"], check=True, timeout=300)
    subprocess.run(["g++", "-std=c++17", "-o", str(tmp_path / "app"), *(str(ENCORE / f) for f in ("main.cpp", "view.cpp", "picture.cpp")),
                    *flags.stdout.split()], check=True, timeout=600)
    for name, text in (("encore-run", "#!/bin/sh\necho '{\"ok\":true,\"installed\":[]}'\n"),
                       ("encore-setup.py", "print('{\"ok\":true}')\n")):
        (tmp_path / name).write_text(text)
        (tmp_path / name).chmod(0o755)
    # a display of this run's own (-displayfd never answers where /tmp/.X11-unix cannot be written, as in WSL)
    display = ":%d" % (200 + os.getpid() % 700)
    x = subprocess.Popen(["Xvfb", display, "-screen", "0", "1280x800x24"], stderr=subprocess.DEVNULL)
    env = dict(os.environ, DISPLAY=display, ENCORE_LIB=str(tmp_path))
    app = None
    try:
        time.sleep(2)
        app = subprocess.Popen([str(tmp_path / "app")], env=env)
        time.sleep(3)  # its programs have answered, the window is drawn: nothing happens any more
        for _ in range(20):  # (2: the window is not there yet, on a machine that is busy)
            closed = subprocess.run([str(tmp_path / "close")], env=env, timeout=10).returncode
            if closed != 2:
                break
            time.sleep(1)
        assert closed == 0 and app.wait(5) == 0
    finally:
        for p in (app, x):
            if p and p.poll() is None:
                p.kill()
                p.wait()


# --- the words
def used_words():
    view = (ENCORE / "view.cpp").read_text(encoding="utf-8")
    words = set(re.findall(r'words\((?:[^()"]*\? )?"([\w.]+)"', view)) | set(re.findall(r': "(\w+)"[,)]', view))
    words -= {"Encore"}  # its name, the same in every language
    words |= set(re.findall(r'fact\("(\w+)"', view)) | {"aboutVenture", "aboutSource", "aboutUnofficial"}
    words |= set(re.findall(r'"(filter[A-Z]\w+)"', view))
    words |= set(re.findall(r'"((?:ask|reports|tested)[A-Z]\w+|tested)"', view))
    model = (ENCORE / "model.h").read_text(encoding="utf-8")
    waits = model[model.index("const char *loading()"):model.index("//! An empty library")]  # shown as words(wait)
    words |= set(re.findall(r'(?:return|\?|nullptr :) "(\w+)"', waits))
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


def test_the_apk_page_says_where_the_files_go(root):
    for file in Path(root, "src/q1lang/lang").glob("*.json"):
        words = json.loads(file.read_text(encoding="utf-8"))
        assert "{0}" in words.get("encore.apkFolder", "") and words.get("encore.apkUsb"), file.name
    assert {"apkFolder", "apkUsb"} <= used_words()


# --- the engine's folder
def test_encore_runs_on_our_kernel_only(root):
    """Both programs ask for the kernel's name before anything else, and it is the name that our kernel is built with."""
    cli = (GAMES / "files/src/encore/cli.cpp").read_text(encoding="utf-8")
    main = cli[cli.index("int main("):]
    assert main.index("on_our_kernel()") < main.index("Here here") < main.index('set_store_headset("MONTEREY")')
    patch = (GAMES / "patches/01-main.patch").read_text(encoding="utf-8")
    assert re.search(r"^@@.*int main\(.*\n(?:[ -].*\n)+\+  if \(!encore::on_our_kernel\(\)\) \{\n(?:\+.*\n)\+    return 1;", patch, re.M)
    name = re.search(r'^CONFIG_LOCALVERSION="(.+)"', Path(root, "kernel/steamos.config").read_text(encoding="utf-8"), re.M)[1]
    assert 'ends_with("%s")' % name in (GAMES / "files/src/encore/rules.h").read_text(encoding="utf-8")


def test_the_rules_of_encore_cli(build_native):
    exe = build_native('#include "encore/rules.h"\n#include "encore/outcome.h"\n#include <cassert>\n#include <string>\n' + r"""
    int main() {
        using namespace encore;
        assert(app_id("2448060205267927") && !app_id("") && !app_id("0123456") && !app_id("12a45") && !app_id("1234"));
        assert(!app_id("123456789012345678901") && !app_id("12345 "));
        assert(our_kernel("4.4.205-monterey-proteus") && our_kernel("7.2.0-monterey-proteus"));
        assert(!our_kernel("") && !our_kernel("4.4.205") && !our_kernel("4.4.205-monterey-proteus-other") && !our_kernel("6.6.87.2-microsoft-standard-WSL2"));
        const long now = 1'800'000'000, day = 86400;
        assert(answer_holds("7", now - 29 * day, "7", now) && !answer_holds("7", now - 31 * day, "7", now));
        assert(!answer_holds("7", now - day, "8", now) && !answer_holds("", 0, "", now) && !answer_holds("7", now + day, "7", now));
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
        assert(added_by_our_layer("VK_KHR_timeline_semaphore") && !added_by_our_layer("VK_KHR_multiview"));
        // Vulkan's extensions, each once (Android 10's loader writes past its heap otherwise), in their order
        const std::string again = "VK_a"; // another pointer to the same name
        const char* names[] = {"VK_b", "VK_a", again.c_str(), "VK_c", "VK_b"};
        const auto once = each_once(5, names);
        assert(once.size() == 3 && once[0] == names[0] && once[1] == names[1] && once[2] == names[3] && each_once(0, nullptr).empty());
        // panels alone on SteamVR get black behind them; a frame with eyes, an empty one, one over the room and another runtime do not
        assert(wants_black_behind(true, true, 1, false) && !wants_black_behind(true, true, 2, true));
        assert(!wants_black_behind(true, true, 0, false) && !wants_black_behind(true, false, 1, false) && !wants_black_behind(false, true, 1, false));
        // VrApi's properties: the field of view and the rate are floats, and no property is on both sides, which would ask for ever
        assert(float_property(7) && float_property(8) && float_property(4) && !float_property(5) && !float_property(130));
        assert(float_status(8) && !float_status(1) && !float_status(13) && !float_status(130));
        assert(kSuggestedFov[0] == 2 * 52 && kSuggestedFov[1] == 2 * 53);
        assert(nominal_rate(71.832f) == 72 && nominal_rate(90.2f) == 90 && nominal_rate(103.9f) == 104 && nominal_rate(75) == 75);
        // the status of a game that says 0 after it was refused a texture and showed nothing
        Outcome o;
        assert(o.status(0) == 0 && o.status(7) == 7);
        o.refused = true;
        assert(o.status(0) == Outcome::kNoPicture && o.status(7) == 7);
        o.frames = 1;
        assert(o.status(0) == 0);
        // pictures: Meta's delivery servers over https, nothing else
        for (auto url : {"https://scontent-cdg4-1.oculuscdn.com/v/a.webp?stp=dst-webp&oh=1", "https://scontent.xx.fbcdn.net/x"})
            assert(picture_address(url));
        for (auto url : {"http://scontent.oculuscdn.com/a", "https://oculuscdn.com.example.org/a", "https://example.org/.oculuscdn.com",
                         "https://x" "@scontent.oculuscdn.com/a", "https://scontent.oculuscdn.com:8443/a", "https://notoculuscdn.com/a",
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


def test_a_recenter_puts_the_origin_under_the_head(build_native):
    """Meta's contract (encore/recenter.h): x, z and yaw of the head, the floor's height kept for the floor-level space."""
    exe = build_native('#include "encore/recenter.h"\n#include <cassert>\n#include <initializer_list>\n' + r"""
    struct Q { float x, y, z, w; };
    struct V { float x, y, z; };
    struct P { Q orientation; V position; };
    bool near(float a, float b) { return std::fabs(a - b) < 1e-4f; }
    int main() {
        using namespace encore;
        const float pi = 3.14159265f;
        // turned a quarter to the left, looking down a little: the heading is the quarter alone
        const Q yaw{0, std::sin(pi / 4), 0, std::cos(pi / 4)}, down{std::sin(-0.2f), 0, 0, std::cos(-0.2f)};
        const Q q{yaw.w * down.x, yaw.y * down.w, -yaw.y * down.x, yaw.w * down.w};
        assert(near(heading(q), pi / 2) && near(heading(yaw), pi / 2) && near(heading(Q{0, 0, 0, 1}), 0));
        const P head{q, {0.4f, 1.6f, -0.95f}};
        const P floor = origin_at_head(head, true), local = origin_at_head(head, false);
        assert(near(floor.position.x, 0.4f) && near(floor.position.y, 0) && near(floor.position.z, -0.95f));
        assert(near(local.position.y, 1.6f) && near(local.position.z, -0.95f));
        for (const P& o : {floor, local}) assert(near(o.orientation.x, 0) && near(o.orientation.z, 0) && near(heading(o.orientation), pi / 2));
    }""", flags=["-I" + str(GAMES / "files/src")])
    subprocess.run([exe], check=True, timeout=10)


def test_a_hand_without_its_controller_is_a_free_hand(build_native):
    """encore/free_hands.h: SteamVR is asked four times a second, only for a game that tracks hands, and one that cannot say changes nothing."""
    exe = build_native('#include "encore/free_hands.h"\n#include <cassert>\n' + r"""
        int main() {
          using A = std::array<bool, 3>;
          encore::FreeHands h;
          int asked = 0;
          auto says = [&](A a) { return [&asked, a](std::array<bool, 2>) { ++asked; return a; }; };
          std::int64_t t = 1'000'000'000;
          assert(!h.update(t, true, says({true, false, false})) && asked == 1);
          assert(!h.update(t + 1'000'000, true, says({true, true, true})) && asked == 1);
          assert(h.update(t += encore::kFreeHandsEvery, true, says({true, true, false})) && h.free[0] && !h.free[1]);
          assert(!h.update(t += encore::kFreeHandsEvery, true, says({true, true, false})));
          assert(!h.update(t += encore::kFreeHandsEvery, true, says({false, false, false})) && h.free[0]);
          assert(h.update(t += encore::kFreeHandsEvery, true, says({true, false, false})) && !h.free[0]);
          assert(!h.update(t += encore::kFreeHandsEvery, false, says({true, true, true})) && !h.free[1]);
          // the game gave up its trackers: it gets its controllers back
          assert(h.update(t += encore::kFreeHandsEvery, true, says({true, true, true})) && h.free[1]);
          asked = 0;
          assert(h.update(t += encore::kFreeHandsEvery, false, says({true, true, true})) && !h.free[1] && !asked);
          // who is asked knows what each hand was: one out of sight stays that (xr/openvr_devices.cpp)
          auto unseen = [](std::array<bool, 2> was) { return A{true, was[0], was[1]}; };
          assert(h.update(t += encore::kFreeHandsEvery, true, says({true, true, false})));
          assert(!h.update(t += encore::kFreeHandsEvery, true, unseen) && h.free[0] && !h.free[1]);
          assert(!h.held(0) && h.held(1));
          assert(!encore::FreeHands{}.held(0) && !encore::FreeHands{}.held(1));  // nobody to ask: as before
        }""", flags=["-I" + str(GAMES / "files/src")])
    subprocess.run([exe], check=True, timeout=10)


def test_a_game_that_requires_hands_still_has_its_controllers():
    """Worn, 2026-12-27, Hand Physics Lab: it requires hand tracking and plays with controllers too. It was given the hands that SteamVR makes from held
    controllers, and goes over to controllers only when no hand is tracked: never."""
    patch = (GAMES / "patches/46-hands-or-controllers.patch").read_text(encoding="utf-8")
    assert "\n+  const bool hands_only = !native.next && requested_sources.empty() && hand_tracking_required() && !controls::plays_with_controllers();\n" in patch
    assert "\n+      out[std::size_t(hand) + 1] = before[std::size_t(hand)];\n" in patch


def test_a_held_controller_is_not_taken_away_for_a_hand():
    """Worn, 2026-12-27, Phantom: Covert Ops (VrApi): the click it asks for never came. The finger's move made SteamVR give a hand, which replaced the
    controller in the list of devices at that very moment (#217)."""
    patch = (GAMES / "patches/48-held-is-no-hand.patch").read_text(encoding="utf-8")
    assert "\n+  if (state().input.free_hands.held(hand) && !state().input.hands_required) return XR_SUCCESS;\n" in patch
    assert "\n+  if (r == XR_SUCCESS && state().input.hands_supported)\n" in patch


def test_a_hand_out_of_sight_is_no_controller():
    """In the hands' mode the free hand's device stays the connected one, seen or not (test_hand_device.cpp has the rule), and it has no render model, by
    which a game is told that the hand holds nothing (encore/free_hands.h)."""
    driver = Path(ROOT) / "src/steamvr-quest1"
    assert 'if (model.Step(now, activated))\n\t\t\t\tVRProperties()->SetStringProperty(container, Prop_RenderModelName_String, "");' in (
        driver / "controllers.cpp").read_text(encoding="utf-8")
    text = (driver / "controllers_update.cpp").read_text(encoding="utf-8")
    taken = text.index("const bool onHand = FreeHandIsDevice(handsMode, frozen);")
    assert taken < text.index("d = freeHand[h];") < text.index("(onHand ? dev[h] : freeHand[h])->Park();") < text.rindex("d->Publish(p);")


def test_the_wrist_points_at_the_knuckles(build_native):
    """encore/wrist.h: a made-up hand, lying any way in space, with a wrist turned as SteamVR's is: it comes back as a Quest has it, for both hands."""
    exe = build_native('#include "encore/wrist.h"\n#include <cassert>\n#include <cstdint>\n' + r"""
        struct V { float x, y, z; }; struct Q { float x, y, z, w; };
        struct Joint { std::uint64_t locationFlags; struct { Q orientation; V position; } pose; float radius; };
        V turn(Q q, V v) {
          const V c{q.y * v.z - q.z * v.y, q.z * v.x - q.x * v.z, q.x * v.y - q.y * v.x};
          const V d{q.y * c.z - q.z * c.y, q.z * c.x - q.x * c.z, q.x * c.y - q.y * c.x};
          return {v.x + 2 * (q.w * c.x + d.x), v.y + 2 * (q.w * c.y + d.y), v.z + 2 * (q.w * c.z + d.z)};
        }
        float dot(V a, V b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
        int main() {
          const Q ways[]{{0, 0, 0, 1}, {1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}, {.5f, .5f, .5f, .5f}, {-.3f, .1f, .9f, .3f}, {.7f, -.7f, .1f, .1f}};
          for (Q way : ways) for (bool left : {true, false}) {
            const float n = std::sqrt(way.x * way.x + way.y * way.y + way.z * way.z + way.w * way.w);
            way = {way.x / n, way.y / n, way.z / n, way.w / n};
            const float thumb = left ? 1 : -1;
            Joint j[26]{};
            const auto put = [&](int i, V v) { v = turn(way, v); j[i].pose.position = {v.x + .4f, v.y + 1.2f, v.z - .3f}; j[i].locationFlags = 2; };
            put(1, {0, 0, 0}); put(7, {thumb * .025f, .002f, -.092f}); put(12, {0, 0, -.095f}); put(17, {thumb * -.02f, .001f, -.088f});
            j[1].pose.orientation = {.3f, .3f, .3f, .85f};
            encore::straighten_wrist(left, j, 2);
            const Q q = j[1].pose.orientation;
            assert(std::fabs(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w - 1) < 1e-4f);
            assert(dot(turn(q, {0, 0, -1}), turn(way, {0, 0, -1})) > .9999f);  // to the middle finger
            assert(dot(turn(q, {0, 1, 0}), turn(way, {0, 1, 0})) > .999f);     // out of the back of the hand, for both hands
            const Q before = j[1].pose.orientation;
            j[1].pose.orientation = {0, 0, 0, 1}; j[17].locationFlags = 0;     // a knuckle out of sight: as it was
            encore::straighten_wrist(left, j, 2);
            assert(j[1].pose.orientation.w == 1); (void)before;
          }
          assert(!encore::wrist_turn(true, {0, 0, 0}, {0, 0, -.1f}, {0, 0, -.1f}, {0, 0, -.09f}));  // on a line
        }""", flags=["-I" + str(GAMES / "files/src")])
    subprocess.run([exe], check=True, timeout=10)
    patch = (GAMES / "patches/47-wrist.patch").read_text(encoding="utf-8")
    assert patch.count("encore::straighten_wrist(") == 2  # OpenXR's games and VrApi's


def test_a_held_controller_is_touched_from_the_start(build_native):
    """encore/first_touch.h (#218): a touch now and then until the first real one, none after it, and again once the hand took its controller back."""
    exe = build_native('#include "encore/first_touch.h"\n#include <cassert>\n' + r"""
        int main() {
          encore::FirstTouch f;
          std::int64_t t = 5'000'000'000;
          assert(!f.update(t, 0, false, false).touch);  // a free hand touches nothing
          assert(f.update(t, 1, true, false).touch && !f.update(t, 0, false, false).touch);
          assert(!f.update(t + encore::kTouchFor, 1, true, false).touch);
          assert(f.update(t + encore::kTouchEvery, 1, true, false).touch);  // a game that was still loading hears the next
          const auto real = f.update(t + 7'000'000'000, 1, true, true);
          assert(!real.touch && real.first && real.after == 7'000'000'000);
          for (int i = 0; i < 100; ++i) {
            const auto s = f.update(t + 7'000'000'000 + i * 100'000'000LL, 1, true, i % 2);
            assert(!s.touch && !s.first);  // from then on the game has what the controller says
          }
          assert(!f.update(t + 20'000'000'000, 1, false, false).touch);
          assert(f.update(t + 21'000'000'000, 1, true, false).touch);
        }""", flags=["-I" + str(GAMES / "files/src")])
    subprocess.run([exe], check=True, timeout=10)
    patch = (GAMES / "patches/45-first-touch.patch").read_text(encoding="utf-8")
    added = [l[1:].strip() for l in patch.splitlines() if l.startswith("+")]
    assert "touch_first();" in added and "!L.free_hands.free" in patch


def test_the_hand_given_to_games_is_as_large_as_a_hand(build_native):
    """encore/hand_shape.h: 17 to 20 cm to the middle finger's tip, each finger's joints further and further out, the knuckles 8 to 10 cm away."""
    exe = build_native('#include "encore/hand_shape.h"\n#include <cassert>\n#include <cmath>\n' + r"""
        int main() {
          const auto& h = encore::kHand;
          assert(h[15].z > .17f && h[15].z < .20f);
          for (int first : {2, 6, 11, 16, 21})
            for (int j = first + 1; j < first + (first == 2 ? 4 : 5); ++j) {
              const float bone = std::hypot(h[j].x - h[j - 1].x, h[j].z - h[j - 1].z);
              assert(h[j].z > h[j - 1].z && bone > .017f && bone < .065f);
            }
          for (int k : encore::kKnuckles) assert(std::hypot(h[k].x, h[k].z) > .08f && std::hypot(h[k].x, h[k].z) < .10f);
        }""", flags=["-I" + str(GAMES / "files/src")])
    subprocess.run([exe], check=True, timeout=10)
    patch = (GAMES / "patches/35-free-hands.patch").read_text(encoding="utf-8")
    added = "\n".join(l[1:] for l in patch.splitlines() if l.startswith("+"))
    assert "follow_free_hands();" in added and "encore::kKnuckles" in added


@pytest.mark.skipif(sys.platform != "linux", reason="Linux's mmap")
def test_a_file_that_a_game_maps_is_not_copied(build_native, tmp_path):
    """encore/file_pages.h: the file's own pages up to its last one, a write that stays the game's, a range that is empty again after it, and of a library
    only the pieces that are still the file's."""
    exe = build_native('#include "encore/file_pages.h"\n#include <cassert>\n#include <cstdio>\n#include <fcntl.h>\n#include <string>\n' + r"""
        std::size_t copied(void* p, std::size_t n) {  // kB of plain memory in the mapping that begins at p
          std::FILE* f = std::fopen("/proc/self/smaps", "r");
          char line[512];
          unsigned long a, b, kb = 0;
          bool here = false;
          while (std::fgets(line, sizeof line, f)) {
            if (std::sscanf(line, "%lx-%lx ", &a, &b) == 2) here = a >= (unsigned long)p && b <= (unsigned long)p + n;
            else if (here && std::sscanf(line, "Anonymous: %lu", &a) == 1) kb += a;
          }
          std::fclose(f);
          return kb;
        }
        int main(int, char** v) {
          using namespace encore;
          const std::uint64_t size = 40 * kPiece, tail = 100;
          std::string text(size + tail, 0);
          for (std::size_t i = 0; i < text.size(); ++i) text[i] = char(i * 7 + i / 4096);
          int fd = open(v[1], O_RDWR | O_CREAT, 0600);
          assert(write(fd, text.data(), text.size()) == ssize_t(text.size()));
          const std::uint64_t range = size + 4 * kPage;
          char* at = static_cast<char*>(mmap(nullptr, range, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0));

          // up to the end of its last page, zeros after its end; what is past that is not touched
          assert(place_file(at, range, fd, 0) == size + kPage);
          assert(!std::memcmp(at, text.data(), text.size()) && at[text.size()] == 0 && copied(at, range) == 0);
          assert(place_file(at, kPage, fd, size + kPage) == 0 && place_file(at + size + kPage, kPage, fd, 1ull << 30) == 0);
          // a write is the game's own, and the file's own again after it is given back
          assert(!mprotect(at, kPage, PROT_READ | PROT_WRITE));
          at[1] ^= 1;
          char c;
          assert(pread(fd, &c, 1, 1) == 1 && c == text[1] && at[1] != text[1] && copied(at, range) == kPage / 1024);
          assert(!madvise(at, kPage, MADV_DONTNEED) && at[1] == text[1]);
          // the next mapping there finds zeros
          assert(unplace(at, range) && !mprotect(at, range, PROT_READ | PROT_WRITE) && at[0] == 0 && at[size] == 0);

          // a library: read in, two of its pieces changed by the relocation
          std::memcpy(at, text.data(), size);
          at[3 * kPiece + 5] ^= 1, at[39 * kPiece] ^= 1;
          const std::string loaded(at, size);
          std::string runs;
          same_runs(at, size, fd, 0, [&](std::uint64_t from, std::uint64_t n) {
            runs += std::to_string(from / kPiece) + "+" + std::to_string(n / kPiece) + " ";
            assert(place_file(at + from, n, fd, from) == n);
          });
          assert(runs == "0+3 4+35 " && !std::memcmp(at, loaded.data(), size) && copied(at, range) <= 2 * kPiece / 1024 + 4 * kPage / 1024);
          // at another place of the file nothing is the same
          same_runs(at, size - kPiece, fd, kPiece, [&](std::uint64_t, std::uint64_t) { assert(false); });
        }""", flags=["-I" + str(GAMES / "files/src")])
    subprocess.run([exe, str(tmp_path / "file")], check=True, timeout=20)
    patch = (GAMES / "patches/44-files-in-place.patch").read_text(encoding="utf-8")
    added = "\n".join(l[1:] for l in patch.splitlines() if l.startswith("+"))
    assert "encore::same_runs(" in added and "platform::unplace(r.start, r.size)" in added and "!(prot & kProtExec) && (placed" in added


def test_a_click_of_the_thumbstick_sets_both_of_vrapis_bits(build_native):
    """encore/vrapi_buttons.h: ovrButton_Joystick and the hand's own ovrButton_LThumb or RThumb, in the state and the capabilities."""
    exe = build_native('#include "encore/vrapi_buttons.h"\nint main() {\n'
                       "static_assert(encore::vrapi_stick_click(false) == 0x80000400u && encore::vrapi_stick_click(true) == 0x80000004u); }",
                       flags=["-I" + str(GAMES / "files/src")])
    subprocess.run([exe], check=True, timeout=10)
    patch = (GAMES / "patches/37-stick-click.patch").read_text(encoding="utf-8")
    added = "\n".join(line[1:] for line in patch.splitlines() if line.startswith("+"))
    assert "click ? encore::vrapi_stick_click(hand)" in added and "| encore::vrapi_stick_click(id == 2) |" in added


def test_a_steamvr_that_has_just_started_is_asked_for_its_gpu_again(build_native):
    """encore/host_gpu.h: until it answers, for as long as it may take to start, and never when asking again is no use."""
    exe = build_native('#include "encore/host_gpu.h"\n#include <cassert>\n' + r"""
        using namespace std::chrono_literals;
        struct Clock {
          using time_point = std::chrono::steady_clock::time_point;
          static inline time_point t{};
          static time_point now() { return t; }
        };
        int main() {
          int asked = 0, slept = 0;
          const auto later = [](int r) { return r != -13; };
          const auto sleep = [&](std::chrono::milliseconds d) { ++slept; Clock::t += d; };
          // it answers at once: no wait
          auto r = encore::ask_host_gpu<Clock>([&] { ++asked; return 0; }, later, sleep);
          assert(r.result == 0 && r.waited == 0ms && asked == 1 && !slept);
          // it answers 6 s later
          const auto ready = Clock::t + 6s;
          r = encore::ask_host_gpu<Clock>([&] { return Clock::t >= ready ? 0 : -2; }, later, sleep);
          assert(r.result == 0 && r.waited == 6s);
          // never: the last answer is given, after the bound
          r = encore::ask_host_gpu<Clock>([] { return -2; }, later, sleep);
          assert(r.result == -2 && r.waited >= encore::kHostGpuWait && r.waited < encore::kHostGpuWait + 1s);
          // SteamVR has gone
          slept = 0;
          r = encore::ask_host_gpu<Clock>([] { return -13; }, later, sleep);
          assert(r.result == -13 && !slept);
        }""", flags=["-I" + str(GAMES / "files/src")])
    subprocess.run([exe], check=True, timeout=10)
    patch = (GAMES / "patches/38-host-gpu.patch").read_text(encoding="utf-8")
    added = "\n".join(line[1:] for line in patch.splitlines() if line.startswith("+"))
    assert "encore::ask_host_gpu(" in added and "result != XR_ERROR_INSTANCE_LOST" in added


def test_angle_uses_the_engines_own_vulkan(build_native):
    """#263: ANGLE opens "libvulkan.so", past our shim and layer; the one that it hands to the engine's callback is not used."""
    patch = (GAMES / "patches/68-angles-vulkan.patch").read_text(encoding="utf-8")
    added = "\n".join(line[1:] for line in patch.splitlines() if line.startswith("+") and not line.startswith("+++"))
    callback = added[added.index("[](void*, PFN_vkGetInstanceProcAddr raw) {"):added.index("};\n", added.index("wrap_pipeline_loader"))]
    exe = build_native("""
        #include <cassert>
        using PFN_vkGetInstanceProcAddr = int (*)();
        static int ours() { return 1; }
        static int libhybris_own() { return 2; }
        static bool there = true;
        static PFN_vkGetInstanceProcAddr loader() { return there ? ours : nullptr; }
        static PFN_vkGetInstanceProcAddr wrap_pipeline_loader(PFN_vkGetInstanceProcAddr f) { return f; }
        int main() {
          PFN_vkGetInstanceProcAddr (*callback)(void*, PFN_vkGetInstanceProcAddr) = %s;
          assert(callback(nullptr, libhybris_own)() == 1);
          there = false;  // no libvulkan.so.1 at all: ANGLE's, better than none
          assert(callback(nullptr, libhybris_own)() == 2);
        }""" % callback)
    subprocess.run([exe], check=True, timeout=10)
    # `--gles-check` tries ANGLE where the headset's own driver is not used, and says what is wrong with it
    assert "own ? std::string() : venture::gfx::check_angle()" in added
    assert "gfx/angle_check.h" in added and (GAMES / "files/src/runtime/gfx/angle_check.cpp").exists()


def test_both_of_a_games_apis_follow_a_recenter():
    """OpenXR's and VrApi's spaces are made again once SteamVR has recentered (patches/13-recenter.patch)."""
    patch = (GAMES / "patches/13-recenter.patch").read_text(encoding="utf-8")
    added = "\n".join(line[1:] for line in patch.splitlines() if line.startswith("+"))
    assert added.count("venture::xr::note_recenter(") == 2 and added.count("venture::xr::apply_recenter(") >= 2
    assert "encore::origin_at_head(head, false)" in added


@pytest.mark.skipif(sys.platform == "win32", reason="Unix's signals")
def test_a_game_that_was_closed_says_nothing_of_the_driver(build_native, tmp_path):
    """Closed three times while it loaded, a slow game had left the headset's own driver for ANGLE, for every game (2026-12-26)."""
    exe = build_native('#include "encore/ending.h"\n#include <cassert>\n' + r"""
    int main(int, char** argv) {
        const std::filesystem::path note = argv[1];
        const auto starts = [&] { std::ofstream(note, std::ios::trunc) << "1 a-1"; };  // the engine's note, as it begins
        using encore::take_back_note;
        for (encore::Ending closed : {encore::Ending{143, true}, {0, false}, {128 + SIGKILL, false}}) {
          const auto before = encore::note_of(note);
          assert(before.empty());
          starts();
          take_back_note(closed, note, before);
          assert(!std::filesystem::exists(note));
        }
        // one that crashed counts, and the next one that is closed leaves that count
        starts();
        take_back_note({128 + SIGSEGV, false}, note, "");
        const auto before = encore::note_of(note);
        assert(before == "1 a-1");
        std::ofstream(note, std::ios::trunc) << "2 a-1";
        take_back_note({143, true}, note, before);
        assert(encore::note_of(note) == "1 a-1");
        // pictures were shown: the note is gone, and stays gone
        std::filesystem::remove(note);
        take_back_note({143, true}, note, before);
        assert(!std::filesystem::exists(note));
    }""", lang="c++", flags=["-std=c++20", "-I" + str(GAMES / "files/src")])
    subprocess.run([exe, str(tmp_path / "own-gles.tries")], check=True, timeout=10)
    cli = (GAMES / "files/src/encore/cli.cpp").read_text(encoding="utf-8")
    assert cli.index("encore::note_of(note)") < cli.index("process.spawn(engine") < cli.index("encore::take_back_note(")


def test_what_a_game_sees_of_the_headsets_own_driver(build_native):
    exe = build_native('#include "gfx/native_gles_rules.h"\n#include <cassert>\n' + r"""
    int main() {
        using namespace venture::gfx::native_gles;
        // a driver that crashed three times is left alone, until the engine is another one
        assert(read_tries("", "a-1").count == 0 && read_tries("2 a-1", "a-1").count == 2 && read_tries("3 a-0", "a-1").count == 0);
        assert(read_tries("x a-1", "a-1").count == 0 && read_tries("99999 a-1", "a-1").count == 0 && read_tries("2", "").count == 0);
        assert(read_tries(write_tries({3}, "a-1"), "a-1").count == kTries);
        // a start with ANGLE is noted as one more: when it showed nothing either, the driver is asked again
        assert(failed_starts(kTries) == kTries && failed_starts(kTries + 1) == 0 && failed_starts(2) == 2);
        // what the checks found, for the same engine alone
        Found f;
        f.sharing = {0, 1, -1, 3, 4, -1, -1, 6};
        f.drawn_fd = f.single = f.layered = true;
        f.resolves = Found::one_view;
        f.copying[copy_kind(true, true, false, false)] = 1;
        f.copying[copy_kind(true, true, true, true)] = -1;
        const char* text = "01-34--611102" "000100000000000-" " a-1";
        assert(write_found(f, "a-1") == text && !read_found(text, "a-2") && !read_found("01-34--611102 a-1", "a-1"));
        assert(!read_found("", "") && !read_found("01-34--711102000100000000000- a-1", "a-1"));
        assert(!read_found("01-34--61-102000100000000000- a-1", "a-1") && !read_found("01-34--611102000400000000000- a-1", "a-1"));
        const auto back = read_found(text, "a-1");
        assert(back && back->sharing == f.sharing && back->copying == f.copying && back->drawn_fd && back->single && back->layered);
        assert(!back->foveated && back->resolves == Found::one_view && read_found(write_found({}, "e"), "e")->sharing[0] == -1);
        // a texel in 8 bits: half floats (1, 0.5, 2, a negative one) and ten bits a channel
        const std::uint8_t half[8] = {0, 0x3c, 0, 0x38, 0, 0x40, 0, 0xbc}, ten[4] = {0xff, 0x03, 0x00, 0xc0};
        assert((eight_bits(2, half) == std::array<std::uint8_t, 4>{255, 128, 255, 0}));
        assert((eight_bits(3, ten) == std::array<std::uint8_t, 4>{255, 0, 0, 255}));
        // where a picture went black
        std::uint8_t texels[16 * 16 * 4] = {};
        const Seen black = look_at(texels, 16, 16), nothing;
        for (int i = 0; i < 16 * 8; ++i) texels[i * 4 + 1] = 200;
        const Seen lit = look_at(texels, 16, 16);
        assert(lit.lit == 50 && lit.points[1][1] == 200 && lit.points[3][1] == 0 && lit.mean > 33 && lit.mean < 34 && black.lit == 0);
        const auto is = [](const char* a, std::string_view b) { return std::string_view(a).find(b) != std::string_view::npos; };
        assert(is(verdict(black, black, black), "the game drew it black") && is(verdict(lit, black, black), "Vulkan does not see"));
        assert(is(verdict(lit, lit, black), "the copy into SteamVR's image is black") && is(verdict(lit, lit, lit), "SteamVR has the picture"));
        assert(is(verdict(lit, lit, nothing), "as far as it was read") && is(verdict(black, lit, lit), "more than OpenGL"));
        Seen brighter = lit;
        brighter.mean += 40;
        assert(is(verdict(lit, lit, brighter), "another picture") && is(verdict(lit, lit, brighter, true), "SteamVR has the picture"));
        std::uint8_t row[64 * 4] = {};
        for (int i = 0; i < 64; ++i) row[i * 4] = i & 1 ? 255 : 0;
        assert(stripes_left(row, 64) == 100);
        for (int i = 0; i < 64; ++i) row[i * 4] = 127;
        assert(stripes_left(row, 64) == 0);
        // Qualcomm's extensions, but not what reaches other processes' memory or Android's buffers
        for (auto yes : {"GL_QCOM_texture_foveated", "GL_OVR_multiview2", "GL_EXT_shader_framebuffer_fetch", "GL_QCOM_tiled_rendering",
                         "GL_KHR_texture_compression_astc_ldr", "GL_OVR_multiview_multisampled_render_to_texture"})
            assert(extension_shown(yes));
        for (auto no : {"GL_EXT_memory_object", "GL_EXT_memory_object_fd", "GL_EXT_external_buffer", "GL_EXT_semaphore_fd", "EGL_KHR_image"})
            assert(!extension_shown(no));
        for (auto no : {"glImportMemoryFdEXT", "glTexStorageMem2DEXT", "glBufferStorageExternalEXT", "glReleaseTexturesANGLE",
                        "glCreateMemoryObjectsEXT", "glSignalSemaphoreEXT"})
            assert(command_blocked(no));
        for (auto yes : {"glTextureFoveationParametersQCOM", "glStartTilingQCOM", "glFramebufferTextureMultiviewOVR", "glBufferStorageEXT"})
            assert(!command_blocked(yes));
        // foveation: sharp in the middle of the lens, which is not the middle of the picture, and less and less around it
        const std::array<float, 4> left = {-.9f, .7f, .8f, -.9f};
        float before = 1;
        for (int level = 1; level <= 3; ++level) {
            const auto p = focal_point(kFoveation[level], left);
            assert(p.x > 0 && p.x < .3f && p.y > 0 && p.y < .3f && p.area >= 0);
            assert(density(p, p.x, p.y) == 1);
            // the edge of the sharp ellipse: that many degrees from where one looks straight ahead
            const float edge = p.x + 2 * std::tan(kFoveation[level].x_degrees * 3.14159265f / 180) / (std::tan(.7f) + std::tan(.9f));
            assert(density(p, edge - .01f, p.y) == 1 && density(p, edge + .05f, p.y) < 1);
            const float corner = density(p, -1, -1);
            assert(corner < before && corner < .3f);
            before = corner;
        }
        assert(focal_point(kFoveation[1], {0, 0, 0, 0}).gain_x == 0); // no field of view known: no foveation
    }""", lang="c++", flags=["-std=c++20", "-I" + str(GAMES / "files/src/runtime")])
    subprocess.run([exe], check=True, timeout=10)


def test_a_game_does_not_see_what_our_vulkan_layer_adds():
    """Every device extension that the layer's manifest and the shim emulate is in added_by_our_layer (encore/rules.h)."""
    rules = (GAMES / "files/src/encore/rules.h").read_text(encoding="utf-8")
    layer = Path(ROOT) / "src/vklayer-steamvr"
    ours = [e["name"] for e in json.loads((layer / "VkLayer_quest1_steamvr_compat.json").read_text())["layer"]["device_extensions"]]
    shim = (layer / "quest1_vkshim.c").read_text(encoding="utf-8")
    table = shim[shim.index("emu_ext[EMU_COUNT] = {"):]
    ours += ["VK_" + n.replace("_EXTENSION_NAME", "") for n in re.findall(r"\{VK_(\w+_EXTENSION_NAME)", table[:table.index("};")])]
    assert len(ours) == 5
    for name in ours:
        assert name.upper() in rules.upper(), name


@pytest.mark.skipif(sys.platform == "win32", reason="Linux's OpenGL and Vulkan")
def test_opengls_pictures_reach_vulkan(tmp_path):
    """native_gles.cpp itself, on Mesa's software drivers: src/questgames/test."""
    software = Path("/usr/share/vulkan/icd.d")
    icd = next((f for f in (software / "lvp_icd.json", software / "lvp_icd.x86_64.json") if f.exists()), None)
    headers = ["-I" + d for d in os.environ.get("Q1_GL_HEADERS", "").split(":") if d]
    if icd is None or not (headers or Path("/usr/include/GLES3/gl32.h").exists()):
        pytest.skip("Mesa's software Vulkan and the headers of OpenGL ES (libgles-dev, libegl-dev, or Q1_GL_HEADERS)")
    test, runtime = GAMES / "test", GAMES / "files/src/runtime"
    subprocess.run(["gcc", "-shared", "-fPIC", "-o", tmp_path / "libhybris-common.so.1", test / "hybris.c", "-ldl"], check=True)
    subprocess.run(["g++", "-std=c++20", "-O1", "-DVK_NO_PROTOTYPES", "-I", test, "-I", runtime, "-I", GAMES / "files/src", *headers, "-o", tmp_path / "x",
                    test / "exchange.cpp", runtime / "gfx/native_gles.cpp", runtime / "gfx/native_gles_check.cpp",
                    runtime / "gfx/native_gles_share.cpp", runtime / "gfx/native_gles_look.cpp",
                    runtime / "gfx/native_gles_copy.cpp",
                    runtime / "gfx/native_gles_pass.cpp", "-rdynamic", "-ldl"], check=True)
    env = dict(os.environ, DATA=str(tmp_path), LD_LIBRARY_PATH=str(tmp_path), VK_ICD_FILENAMES=str(icd), LIBGL_ALWAYS_SOFTWARE="1",
               EGL_PLATFORM="surfaceless")
    run = subprocess.run([tmp_path / "x"], env=env, capture_output=True, text=True, timeout=60)
    if run.returncode == 77 and " is missing" in run.stdout:
        pytest.skip("this Mesa cannot share memory: " + run.stdout.strip().splitlines()[-1])
    assert run.returncode == 0 and run.stdout.endswith("OK\n"), run.stdout + run.stderr
    # what a game needs: two views in a pass, samples
    for what in ("multiview, two layers", "a sync file (", "Vulkan, two views in a pass, 4 samples, resolved, drawn"):
        assert re.search("ok      .*" + re.escape(what), run.stdout), run.stdout
    assert "NOT ok  foveation" in run.stdout and "foveation off" in run.stdout  # Mesa has none
    # the next start of the same engine takes what this one found
    again = subprocess.run([tmp_path / "x"], env=env, capture_output=True, text=True, timeout=60)
    assert again.returncode == 0 and "multiview, two layers" not in again.stdout and "order kept by a sync file;" in again.stdout
    assert "what an earlier start found holds: one picture is tried" in again.stdout
    # another driver under the same engine: everything is tried again, once
    (tmp_path / "own-gles.driver").write_text("another")
    moved = subprocess.run([tmp_path / "x"], env=env, capture_output=True, text=True, timeout=60)
    assert "every check: nothing kept for this driver" in moved.stdout and "multiview, two layers" in moved.stdout
    # with gralloc buffers, played: the best way, and none is left over; every way is right in the end
    (tmp_path / "own-gles.found").unlink()
    run = subprocess.run([tmp_path / "x"], env=dict(env, GRALLOC="1", ALL="1", VENTURE_XR_DUMP_DIR=str(tmp_path / "dump")),
                         capture_output=True, text=True, timeout=90)
    assert run.returncode == 0 and run.stdout.endswith("OK\n"), run.stdout + run.stderr
    assert "shared as: a gralloc buffer, compressed; two layers: a gralloc buffer, compressed" in run.stdout
    assert "NOT ok" not in run.stdout.replace("NOT ok  foveation", "") and "way 6" in run.stdout
    # every kind of copy into SteamVR's image, in each way
    kinds = re.findall(r"^  into SteamVR's picture.*", run.stdout, re.M)
    assert len(set(kinds)) == 16 and all(k.count(": ok") == 4 for k in kinds) and "RGBA8 made sRGB, turned over, smaller; a pass: ok" in run.stdout
    # looked at (native_gles_look.cpp): three pictures of two layers, at three places, upright
    assert run.stdout.count("SteamVR has the picture") == 6 and "WARNING Look" not in run.stdout
    assert len(list((tmp_path / "dump").iterdir())) == 18
    pictures = [(tmp_path / "dump" / ("look-10-0-%s.ppm" % n)).read_bytes() for n in ("1-game", "2-shared", "3-steamvr")]
    assert pictures[0].startswith(b"P6\n32 24\n255\n\0\0\0") and pictures[0] == pictures[1] == pictures[2]
    # three starts that ended before a picture: each begins a way further, the fourth leaves the driver alone
    engine = (tmp_path / "own-gles.found").read_text().split(" ", 1)[1]
    for failed, way in ((1, "a gralloc buffer, compressed, of one format"), (2, "Vulkan's memory, compressed, dedicated")):
        (tmp_path / "own-gles.tries").write_text("%d %s" % (failed, engine))
        run = subprocess.run([tmp_path / "x"], env=dict(env, GRALLOC="1"), capture_output=True, text=True, timeout=60)
        assert run.returncode == 0 and "shared as: %s; two" % way in run.stdout, run.stdout + run.stderr
    (tmp_path / "own-gles.tries").write_text("3 " + engine)
    run = subprocess.run([tmp_path / "x"], env=env, capture_output=True, text=True, timeout=60)
    assert run.returncode == 77 and "left alone" in run.stdout
    off = subprocess.run([tmp_path / "x"], env=dict(env, ENCORE_GLES="angle"), capture_output=True, text=True, timeout=60)
    assert off.returncode == 77 and "not asked for" in off.stdout


def test_what_holds_a_frame_is_read_from_the_traces(tmp_path):
    """tools/headset-dev/questgames/frames.py: an app's submission held by a semaphore that vrcompositor signals."""
    app, compositor, engine, pages = [], [], [], []
    for n in range(4):
        t = 1000000 + n * 14000000
        engine += ["%d 7 engine +xr_end_frame 0 0 -" % t, "%d 7 engine -xr_end_frame 0 0 -" % (t + 12000000)]
        app += ["%d 7 render submit %d 0 vrclient.so+0x10" % (t + 1000, n + 1), "%d 8 q1compat_submit work %d 0 -" % (t + 2000, n + 1),
                "%d 8 q1compat_submit work-wait 55 %d -" % (t + 3000, n + 9),
                "%d 8 q1compat_submit work-waited 55 %d -" % (t + 11003000, n + 9),
                "%d 8 q1compat_submit in-driver %d 0 -" % (t + 11100000, n + 1)]
        compositor += ["%d 3 done gpu-signal 55 %d x.so+0x1" % (t + 11000000, n + 9)]
        # a program that draws two pictures for each one the GPU gets to
        pages += ["%d 5 page submit %d 0 x.so+0x1" % (t + k * 1000, 2 * n + k + 1) for k in (0, 1)]
        pages += ["%d 6 worker in-driver %d 0 -" % (t + 3000, n + 1), "%d 6 done gpu-done %d 0 -" % (t + 5003000, n + 1)]
    files = []
    for name, lines in (("encore-engine-1", app), ("vrcompositor-2", compositor), ("engine-1", engine), ("vrwebhelper-4", pages)):
        files.append(tmp_path / ("quest1-apptrace-%s.txt" % name))
        files[-1].write_text("\n".join(lines) + "\n")
    out = subprocess.run([sys.executable, Path(ROOT) / "tools/headset-dev/questgames/frames.py", *files], check=True, capture_output=True,
                         text=True).stdout
    assert re.search(r"xr_end_frame +4 x +mean +12\.00", out) and re.search(r"given to the driver +4 x +mean +11\.10", out), out
    assert re.search(r"vrwebhelper +\d+ +\d+ +4 +4 x +mean +5\.00", out), out
    assert re.search(r"55 +work-wait +<- vrcompositor gpu-signal +4 x +mean +11\.00", out), out
    assert "== 2 frames" in out and out.count("work-waited") == 2


@pytest.mark.skipif(sys.platform != "linux", reason="Linux's processes")
def test_the_engines_half_of_that_trace(build_native):
    exe = build_native('#include "encore/crash.h"\n' + r"""
    #include <thread>
    int main() {
        for (int i = 0; i < 230; ++i) {
            if (i == 5) close(open("/tmp/quest1-apptrace", O_CREAT | O_WRONLY, 0644)), utimensat(AT_FDCWD, "/tmp/quest1-apptrace", nullptr, 0);
            const encore::Doing now("a b");
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }""", lang="c++", flags=["-std=c++20", "-I" + str(GAMES / "files/src")])
    try:
        run = subprocess.Popen([exe], env=dict(os.environ, ENCORE_TRACE="1"))
        assert run.wait(timeout=20) == 0
        lines = Path("/tmp/quest1-apptrace-engine-%d.txt" % run.pid).read_text().splitlines()
        assert len(lines) > 300 and re.fullmatch(r"\d+ \d+ engine [+-]a_b 0 0 -", lines[0])
    finally:
        for f in Path("/tmp").glob("quest1-apptrace*"):
            f.unlink()


@pytest.mark.skipif(sys.platform != "linux", reason="Linux's processes")
def test_a_crash_in_a_driver_has_a_name(build_native):
    exe = build_native('#include "encore/crash.h"\n' + r"""
    #include <cassert>
    #include <string>
    #include <sys/mman.h>
    int main(int, char** args) {
        char out[200];
        // a file mapped as libhybris maps its libraries: at another place, from another page of it
        const int fd = open(args[0], O_RDONLY);
        auto* p = static_cast<char*>(mmap(nullptr, 4096, PROT_READ, MAP_PRIVATE, fd, 4096));
        assert(p != MAP_FAILED && encore::mapped_at(std::uintptr_t(p) + 0x123, out, sizeof out));
        assert(std::string(out).ends_with("+0x1123") && out[0] != '/');
        auto* none = mmap(nullptr, 4096, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        assert(!encore::mapped_at(std::uintptr_t(none), out, sizeof out) && !encore::mapped_at(1, out, sizeof out));
        {
            const encore::Doing a("a");
            const encore::Doing b("b");
            assert(std::string(encore::doing) == "b");
        }
        assert(!encore::doing);
    }""", lang="c++", flags=["-std=c++20", "-I" + str(GAMES / "files/src")])
    subprocess.run([exe], check=True, timeout=10)


@pytest.mark.skipif(sys.platform != "linux", reason="Linux's processes")
def test_the_javas_tools_start_out_of_the_games_addresses(build_native):
    """encore/fixed_addresses.h: what is started lies where it lay before, and this process's own setting is put back."""
    exe = build_native('#include "encore/fixed_addresses.h"\n' + r"""
    #include <cassert>
    #include <cstdio>
    #include <spawn.h>
    #include <sys/wait.h>
    extern char** environ;
    int main(int n, char** args) {
        if (n > 1) return std::printf("%p %p\n", (void*)&std::printf, (void*)&main) < 0;
        const int before = personality(0xffffffff);
        for (int i = 0; i < 4; ++i) {
            const encore::FixedAddresses fixed;
            char* child[] = {args[0], (char*)"child", nullptr};
            pid_t pid;
            int status = 1;
            assert(!posix_spawn(&pid, args[0], nullptr, nullptr, child, environ) && waitpid(pid, &status, 0) == pid && !status);
        }
        assert(personality(0xffffffff) == before);
    }""", lang="c++", flags=["-std=c++20", "-I" + str(GAMES / "files/src")])
    run = subprocess.run([exe], check=True, capture_output=True, text=True, timeout=10)
    assert len(run.stdout.splitlines()) == 4 and len(set(run.stdout.splitlines())) == 1, run.stdout
    patch = (GAMES / "patches/07-steamvr.patch").read_text(encoding="utf-8")
    assert re.search(r"^\+.*FixedAddresses", patch, re.M)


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
    # the engine ends on details without a type: an empty answer stopped every game of an account after 5 s (2026-12-24)
    assert 'Json{{"details", launch_details_json(LaunchDetails{})}}' in play
    # and a picture is asked for without the account: no token near these requests
    look = cli[cli.index("void look("):cli.index("int art(")]
    assert "token" not in look.replace("no token and no name", "") and "session" not in look and "get_image(url)" in look
    cut = (GAMES / "cut.txt").read_text(encoding="utf-8").split()
    assert "src/common/library/import.cpp" in cut and "src/common/android/adb.cpp" in cut


# --- a game in SteamVR: its name, its pictures, the dashboard out of its way, a start without waits
def test_steamvr_has_every_installed_game_by_its_name_and_no_removed_one(setup, monkeypatch):
    calls = []
    monkeypatch.setattr(setup, "vrdash", lambda *w: calls.append(w))
    monkeypatch.setattr(setup, "steamvr_runs", lambda: False)  # (another test's made-up vrserver was seen now and then, and asked for one call more)
    os.makedirs(setup.art("10001")[1])
    (Path(setup.art("10001")[1]) / "wide.jpg").write_bytes(b"picture")
    want = {"app": {"name": "Encore"}, "10001": {"name": "One\nof  two"}, "10002": {"name": "Two"}}
    state = {"app": 3000000001, "10001": 1234567890, "10002": None}  # the second was added the older way: no number
    setup.register(want, state)
    apps = {a["app_key"]: a for a in json.loads(Path(setup.VRMANIFEST).read_text(encoding="utf-8"))["applications"]}
    assert set(apps) == {"steam.app.1234567890", "encore.app.10002"}  # not the app itself
    one = apps["steam.app.1234567890"]
    assert one["strings"]["en_us"]["name"] == "One of two" and one["arguments"] == "play 10001"
    assert one["image_path"].endswith("wide.jpg") and "image_path" not in apps["encore.app.10002"]
    assert one["binary_path_linux_arm"] == one["binary_path_linux"] == "/usr/local/bin/encore"  # without it SteamVR leaves the game out
    assert calls == [("manifest", setup.VRMANIFEST)]
    setup.register(want, state)
    assert len(calls) == 1  # unchanged: SteamVR is left alone
    del want["10001"]
    setup.register(want, state)
    assert "One of two" not in Path(setup.VRMANIFEST).read_text(encoding="utf-8") and len(calls) == 2
    assert "Venture" not in Path(setup.VRMANIFEST).read_text(encoding="utf-8")
    # one of an older Encore is brought up to date before a game starts, and otherwise left alone
    new = Path(setup.VRMANIFEST).read_text(encoding="utf-8")
    old = json.loads(new)
    del old["applications"][0]["binary_path_linux_arm"]
    Path(setup.VRMANIFEST).write_text(json.dumps(old))
    setup.renew_manifest()
    assert json.loads(Path(setup.VRMANIFEST).read_text(encoding="utf-8")) == json.loads(new)
    monkeypatch.setattr(setup, "write_manifest", None)
    setup.renew_manifest()
    Path(setup.VRMANIFEST).unlink()
    setup.renew_manifest()


def test_an_uninstalled_games_rate_leaves_steamvrs_settings(setup, tmp_path, monkeypatch):
    calls = []
    monkeypatch.setattr(setup, "vrdash", lambda *w: calls.append(w))
    monkeypatch.setattr(setup, "VRSETTINGS", str(tmp_path / "steamvr.vrsettings"))
    os.makedirs(setup.DATA, exist_ok=True)
    settings = {"steamvr": {"preferredRefreshRate": 89.77}, "steam.app.11": {"preferredRefreshRate": 71.82},
                "steam.app.12": {"preferredRefreshRate": 71.82, "resolutionScale": 80}, "steam.app.13": {"preferredRefreshRate": 71.82}}
    (tmp_path / "steamvr.vrsettings").write_text(json.dumps(settings))
    want = {"app": {"name": "Encore"}, **{"1000%d" % i: {"name": "G%d" % i} for i in (1, 2, 3)}}
    state = {"app": 1, "10001": 11, "10002": 12, "10003": 13}
    setup.register(want, state)
    assert json.loads((tmp_path / "steamvr.vrsettings").read_text()) == settings  # nothing was uninstalled
    # SteamVR is down: its file is changed, and only what was written for these games
    monkeypatch.setattr(setup, "steamvr_runs", lambda: False)
    del want["10001"], want["10002"]
    setup.register(want, state)
    assert json.loads((tmp_path / "steamvr.vrsettings").read_text()) == {
        "steamvr": {"preferredRefreshRate": 89.77}, "steam.app.12": {"resolutionScale": 80}, "steam.app.13": {"preferredRefreshRate": 71.82}}
    # it runs, and would write its own over the file: it is asked
    monkeypatch.setattr(setup, "steamvr_runs", lambda: True)
    calls.clear()
    del want["10003"]
    setup.register(want, state)
    assert calls == [("forget", "steam.app.13"), ("manifest", setup.VRMANIFEST)]


def test_an_uninstalled_game_leaves_no_folder_and_no_log(build_native, tmp_path):
    exe = build_native('#include "encore/leftovers.h"\nint main(int, char** v) { encore::remove_leftovers(v[1], v[2], v[3]); }',
                       lang="c++", flags=["-std=c++20", "-I" + str(GAMES / "files/src")])
    data = tmp_path / "data"
    for folder in ("games/org.a.b", "games/org.a.b.c/1", "cache/org.a.b", "logs", "accounts/x/org.a.b"):
        (data / folder).mkdir(parents=True)
    logs = ["org.a.b.log", "org.a.b.prev.log", "org.a.b.out", "org.a.b.prev.out", "org.a.b.prepare.log", "org.a.b.c.log", "encore.log"]
    for name in logs:
        (data / "logs" / name).write_text("x")
    subprocess.run([exe, data, data / "games", "org.a.b"], check=True)
    assert sorted(p.name for p in (data / "logs").iterdir()) == ["encore.log", "org.a.b.c.log"]
    assert [p.name for p in (data / "games").iterdir()] == ["org.a.b.c"] and not list((data / "cache").iterdir())
    assert (data / "accounts/x/org.a.b").is_dir()  # the saves
    subprocess.run([exe, data, data / "games", "org.a.b.c"], check=True)
    assert (data / "games/org.a.b.c/1").is_dir()  # not empty: a version that could not be removed is still listed


@pytest.mark.skipif(os.name == "nt", reason="process groups")
def test_an_installation_does_what_the_first_start_would(build_native, tmp_path):
    """2026-12-27: YouTube VR's first start converted its Java code for minutes with nothing to see. The engine's own words for that work alone,
    and not beside another game."""
    exe = build_native('#include "encore/prepare.h"\n#include <cstdio>\n' + r"""
    int main(int, char** v) {
        std::printf("%d%d\n", encore::may_prepare("7", v[1], v[1]), encore::may_prepare("7", nullptr, v[1]));
        if (*v[2] == '?') std::printf("%d%d\n", encore::nobody_wears(std::string(v[1]) + "/unworn"), encore::nobody_wears(v[1]));
        for (const auto& w : encore::prepare_words("/g/org.a.b/7", "org.a.b", v[2], "/d", 5)) std::puts(w.c_str());
    }""", lang="c++", flags=["-std=c++20", "-I" + str(GAMES / "files/src")])

    def run(account=""):
        return subprocess.run([exe, str(tmp_path), account], check=True, capture_output=True, text=True, timeout=10).stdout.splitlines()

    assert run() == ["11", "--prepare", "--game", "/g/org.a.b/7", "--package", "org.a.b", "--parent-pid", "5", "--log", "/d/logs/org.a.b.prepare.log"]
    assert run("me")[-2:] == ["--account", "me"]
    assert run("?")[1] == "01"  # (Monado's file is there while nobody wears the headset)
    (tmp_path / "encore-game").write_text("42\n")
    assert run()[0] == "11"  # it was killed, and left its file
    (tmp_path / "42").mkdir()
    for words, may in ((["/e/encore-cli", "play", "8"], "0"), (["/e/encore-cli", "play", "8", "--log-level", "2"], "0"),
                       (["/e/encore-cli", "play", "7"], "1"), (["/usr/bin/other", "play", "8"], "1"), (["x"], "1"), ([], "1")):
        (tmp_path / "42/cmdline").write_bytes(b"".join(w.encode() + b"\0" for w in words))
        assert run()[0] == may + "1", words
    cli = (GAMES / "files/src/encore/cli.cpp").read_text(encoding="utf-8")
    # all the games after an update: only while nobody looks, and without keeping a game that was just installed waiting
    assert "(wanted || encore::nobody_wears()) && encore::may_prepare(id)" in cli and "prepare_one(here, one, !id.empty());" in cli
    one = cli[cli.index("void prepare_one("):cli.index("\nint prepare(")]
    assert one.index("if (!may()) continue;") < one.index('"prepare.lock"') < one.rindex("if (!may()) continue;") < one.index("process.spawn(") and cli.count('"prepare.lock"') == 1
    for done in ("int install(", "int add("):  # the store's games and those the user brought, once told that they are there
        body = cli[cli.index(done):]
        assert body.index('say({{"ok", true}') < body.index('spawn_alone(paths::executable().string(), {"prepare", ') < body.index("\n}\n")
    for n, (name, alone) in enumerate((("bash", True), ("vrlink", False), ("streaming_clien", False), ("wineserver64", False), ("wine", True))):
        proc = tmp_path / ("proc%d" % n)
        for pid, comm in (("1", "systemd"), ("x", "vrlink"), ("812", name)):
            (proc / pid).mkdir(parents=True)
            (proc / pid / "comm").write_text(comm + "\n")
        (proc / "813").mkdir()  # (it went)
        assert subprocess.run([exe, str(proc), ""], stdout=subprocess.PIPE, text=True, check=True).stdout.startswith("%d" % alone), name  # a stream, a Windows game


def test_a_ring_s_slots_share_one_chain_of_steamvr_s(build_native):
    exe = build_native('#include "encore/places.h"\n#include <cassert>\n#include <cstdio>\n' + r"""
    int main() {
        int left, right;
        for (int slot : {0, 1, 2}) {  // three frames, each with the slot that the game drew last, for both eyes and in two layers
            encore::Places frame;
            assert(frame.of(&left, slot) == 0 && frame.of(&left, slot) == 0 && frame.of(&right, slot) == 0);
        }
        encore::Places frame;  // two pictures of one ring in one frame: each needs a chain
        assert(frame.of(&left, 2) == 0 && frame.of(&left, 0) == 1 && frame.of(&left, 2) == 0 && frame.of(&left, 1) == 2 && frame.of(&right, 1) == 0);
        std::puts("ok");
    }""", lang="c++", flags=["-std=c++20", "-UNDEBUG", "-I" + str(GAMES / "files/src")])
    assert subprocess.run([exe], capture_output=True, text=True, timeout=10).stdout == "ok\n"
    patch = (GAMES / "patches/39-pictures-once.patch").read_text(encoding="utf-8")
    assert patch.count("+    const auto chain = ring.host_chain(places.of(&ring, slot), ") == 2


def test_a_game_s_queue_is_left_before_its_frame_ends():
    """Gorilla Tag stood still for good at its first slow frame (2026-12-27): End waited for a thread that needed the queue's lock."""
    patch = (GAMES / "patches/40-queue-before-end.patch").read_text(encoding="utf-8")
    assert "+  images.leave_queue();\n   r = session().end(&end, " in patch
    assert "+    if (guest_queue_.owns_lock()) guest_queue_.unlock();" in patch


def test_an_app_that_may_not_know_who_plays_gets_user_0():
    """The Z-Race demo quit on an error where the headset's own system says yes, 0 and no name (2026-12-27). Whether the account owns it is asked apart."""
    patch = (GAMES / "patches/41-no-user-id.patch").read_text(encoding="utf-8")
    assert '+        if (id != "0" && !valid_id(id)) {' in patch
    assert "-  if (!r.error && !r.user.id) r.error = failure(ErrorCode::invalid_response);" in patch
    assert "entitle" not in "".join(line for line in patch.splitlines() if line[:1] in "+-")


def test_a_sky_that_its_matrix_mirrors_is_upright():
    """V-Speedway's stood upside down, with its "LOADING" (2026-12-27). Venture turned a cylinder back already."""
    patch = (GAMES / "patches/42-sky-upright.patch").read_text(encoding="utf-8")
    assert "unmirrored_cylinder(src.tan_angles), head, venture::xr::LayerShape::far_sphere" in patch


@pytest.mark.skipif(os.name == "nt", reason="process groups")
def test_a_preparation_that_gives_way_leaves_nothing_running(build_native):
    """The converter is a child of the engine's child: it went on alone (2026-12-27)."""
    exe = build_native('#include "encore/prepare.h"\n#include <sys/wait.h>\n#include <cassert>\n#include <cstdio>\n' + r"""
    int main() {
        int pipes[2];
        assert(!pipe(pipes));
        encore::end_the_others();  // no group of its own (a shell's): nobody is touched
        const pid_t cli = fork();
        if (!cli) {
            setsid();
            if (!fork()) {
                const pid_t converter = fork();
                if (!converter) { pause(); _exit(0); }
                assert(write(pipes[1], &converter, sizeof converter) == sizeof converter);
                pause();
            }
            usleep(200000);
            encore::end_the_others();
            _exit(7);
        }
        pid_t converter = 0;
        assert(read(pipes[0], &converter, sizeof converter) == sizeof converter);
        int status = 0;
        assert(waitpid(cli, &status, 0) == cli && WIFEXITED(status) && WEXITSTATUS(status) == 7);  // itself goes on
        close(pipes[1]);
        char c;
        assert(read(pipes[0], &c, 1) == 0);  // nobody holds the other end any more
        std::puts("ok");
    }""", lang="c++", flags=["-std=c++20", "-UNDEBUG", "-I" + str(GAMES / "files/src")])
    assert subprocess.run([exe], capture_output=True, text=True, timeout=10, start_new_session=True).stdout == "ok\n"


def test_the_converter_of_a_games_java_may_take_less_memory(setup, tmp_path):
    release, linked = tmp_path / "release.class", tmp_path / "linked.class"
    text = lambda t: b"\x01" + bytes([0, len(t)]) + t  # noqa: E731 (a text in a class file)
    release.write_bytes(b"\xca\xfe\xba\xbe" + text(b"java") + text(b"-Xmx2g") + text(b"-cp"))
    os.link(release, linked)
    setup.lighten(str(linked))
    assert linked.read_bytes() == b"\xca\xfe\xba\xbe" + text(b"java") + text(b"-Xmx640m") + text(b"-cp")
    assert b"-Xmx2g" in release.read_bytes()  # the release's own file stays as it came
    setup.lighten(str(linked))  # nothing to change: as it is
    assert linked.read_bytes().count(b"-Xmx640m") == 1


def test_encore_cli_and_the_setup_give_a_game_the_same_key(build_native, setup):
    exe = build_native('#include "encore/rules.h"\n#include <cstdio>\n' + r"""
    int main() {
        std::printf("%s %s %llu", encore::vr_key("10001", 1234567890u).c_str(), encore::vr_key("10001", 0).c_str(),
                    (unsigned long long)encore::steam_game_id(1234567890u));
    }""", lang="c++", flags=["-std=c++20", "-I" + str(GAMES / "files/src")])
    out = subprocess.run([exe], check=True, capture_output=True, text=True, timeout=10).stdout.split()
    assert out == [setup.vr_key("10001", 1234567890), setup.vr_key("10001", None), str((1234567890 << 32) | 0x02000000)]


def test_a_running_games_key_for_the_driver(setup, tmp_path, monkeypatch, capsys, root):
    # driver_quest1 gives the game 72 Hz under this key (quest1_rate_lock.h)
    monkeypatch.setattr(setup, "STATE", str(tmp_path / "steam.json"))
    assert setup.vr_key_of("10001") == "encore.app.10001"
    (tmp_path / "steam.json").write_text('{"app": 1, "10001": 1234567890}')
    assert setup.main(["vrkey", "10001"]) == 0
    assert capsys.readouterr().out == "steam.app.1234567890\n"
    (tmp_path / "steam.json").write_text("[")
    assert setup.vr_key_of("10001") == "encore.app.10001"
    run = open(root + "/src/encore/encore-run", encoding="utf-8").read()
    assert 'vrkey "$2" > "$G-key.new"' in run
    # gone with the game, once vrdash has read it (test_encore_ending.py runs the script)
    assert run.index('rm -f "$W" "$G"\n') < run.index("wait $K $OVER\n") < run.index('rm -f "$G-key"\n')


def test_the_libraries_are_checked_with_a_zips_crc(build_native):
    import random
    import shutil
    import zlib
    data = random.Random(1).randbytes(70001)
    cases = [data[:n] for n in (0, 1, 7, 8, 9, 65536, 70001)]
    source = '#include "encore/crc32.h"\n#include <cstdio>\n#include <vector>\n' + r"""
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif
    int main() {
#ifdef _WIN32
        _setmode(0, _O_BINARY);  // (its standard input ends at a byte 26)
#endif
        std::vector<unsigned char> all(70001);
        if (std::fread(all.data(), 1, all.size(), stdin) != all.size()) return 1;
        for (std::size_t n : {0, 1, 7, 8, 9, 65536, 70001}) std::printf("%u ", encore::crc32(0, all.data(), n));
        std::printf("%u", encore::crc32(encore::crc32(0, all.data(), 13), all.data() + 13, all.size() - 13));  // in two parts
    }"""
    flags = ["-std=c++20", "-I" + str(GAMES / "files/src")]
    runs = [[build_native(source, lang="c++", flags=flags)]]
    cross, qemu = shutil.which("aarch64-linux-gnu-g++"), shutil.which("qemu-aarch64-static") or shutil.which("qemu-aarch64")
    if cross and qemu:  # the CPU's instruction, as the headset runs it
        src = Path(runs[0][0]).with_name("arm.cpp")
        src.write_text(source, encoding="utf-8")
        arm = src.with_suffix("")
        subprocess.run([cross, "-O2", "-static", "-mcpu=cortex-a73", "-o", arm, src, *flags], check=True)
        runs.append([qemu, str(arm)])
    for run in runs:
        out = subprocess.run(run, input=data, check=True, capture_output=True, timeout=30).stdout.split()
        assert [int(v) for v in out] == [zlib.crc32(c) for c in cases] + [zlib.crc32(data)]


@posix
def test_the_engine_asks_vrdash_once_and_without_what_was_preloaded_into_it(build_native, tmp_path):
    log = tmp_path / "asked"
    fake = tmp_path / "vrdash"
    fake.write_text('#!/bin/sh\necho "$* preload=${LD_PRELOAD-none}" >> "%s"\n' % log)
    fake.chmod(0o755)
    exe = build_native('#include "encore/helper.h"\n#include <cstdio>\n' + r"""
    int main() {
        using namespace encore;
        wait_helper(identify_to_steamvr(), std::chrono::seconds(5));
        std::printf("%d", int(getpid()));
        close_dashboard_once();
        close_dashboard_once();
        std::this_thread::sleep_for(std::chrono::seconds(1));
    }""", lang="c++", flags=["-std=c++20", "-pthread", "-I" + str(GAMES / "files/src")])
    env = dict(os.environ, ENCORE_VRDASH=str(fake), ENCORE_VR_KEY="steam.app.7", ENCORE_VR_MANIFEST="/m", LD_PRELOAD="libdl.so.2")
    pid = subprocess.run([exe], env=env, check=True, capture_output=True, text=True, timeout=20).stdout
    assert log.read_text().splitlines() == ["identify %s steam.app.7 /m preload=none" % pid, "close preload=none"]
    # try.sh, and a PC: nothing is asked
    log.unlink()
    env.pop("ENCORE_VRDASH")
    subprocess.run([exe], env=env, check=True, capture_output=True, timeout=20)
    assert not log.exists()


FAKE_OPENVR = r"""
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <unistd.h>
namespace vr {
enum EVRInitError { VRInitError_None };
enum EVRApplicationType { VRApplication_Overlay, VRApplication_Utility, VRApplication_Background };
enum EVRApplicationError { VRApplicationError_None, VRApplicationError_UnknownApplication = 104,
    VRApplicationError_ApplicationAlreadyRunning = 106, VRApplicationError_OldApplicationQuitting = 112 };
enum EVRSceneApplicationState { EVRSceneApplicationState_None, EVRSceneApplicationState_Starting, EVRSceneApplicationState_Quitting,
    EVRSceneApplicationState_Running, EVRSceneApplicationState_Waiting };
enum EVROverlayError { VROverlayError_None, VROverlayError_UnknownOverlay };
typedef uint64_t VROverlayHandle_t;
static const VROverlayHandle_t k_ulOverlayHandleInvalid = 0;
static const uint32_t k_unVROverlayMaxNameLength = 128;
inline void said(const std::string &s) { FILE *f = fopen(getenv("LOG"), "a"); fprintf(f, "%s\n", s.c_str()); fclose(f); }
inline bool pressed(const char *what) {
    char line[64] = "";
    if (FILE *f = fopen(getenv("PRESS"), "r")) { (void)!fgets(line, sizeof line, f); fclose(f); }
    return std::string(line).find(what) != std::string::npos;
}
// AWAKE: it is there from the start, else once it is simulated
inline bool controller() { static bool there = getenv("AWAKE") != nullptr; return there = there || pressed("connected"); }
struct IVROverlay {
    // open until the button was pressed, by a controller that SteamVR has
    bool IsDashboardVisible() { return getenv("OPEN") && !(pressed("system") && controller()); }
    void ShowDashboard(const char *) { said("show"); }
    EVROverlayError FindOverlay(const char *, VROverlayHandle_t *) { return VROverlayError_UnknownOverlay; }
    bool GetOverlayName(VROverlayHandle_t, char *, uint32_t) { return false; }
};
struct IVRApplications {
    bool IsApplicationInstalled(const char *) { return getenv("KNOWN") != nullptr; }
    EVRApplicationError AddApplicationManifest(const char *p, bool) { said(std::string("add ") + p); return VRApplicationError_None; }
    EVRApplicationError RemoveApplicationManifest(const char *p) { said(std::string("remove ") + p); return VRApplicationError_None; }
    EVRApplicationError IdentifyApplication(uint32_t pid, const char *k) { said("identify " + std::to_string(pid) + " " + k); return VRApplicationError_None; }
    // the application that is there answers BUSY questions with that it ends
    int asked = 0;
    EVRApplicationError PerformApplicationPrelaunchCheck(const char *k) {
        said(std::string("launch ") + k + (getenv("SteamAppId") ? " as Steam's" : ""));
        return getenv("BUSY") && asked++ < atoi(getenv("BUSY")) ? EVRApplicationError(atoi(getenv("WHY"))) : VRApplicationError_None;
    }
    EVRApplicationError CancelApplicationLaunch(const char *k) { said(std::string("cancel ") + k); return VRApplicationError_None; }
    // SCENE: the states it goes through, one a question
    EVRSceneApplicationState GetSceneApplicationState() {
        const std::string s = getenv("SCENE") ? getenv("SCENE") : "0";
        return EVRSceneApplicationState(s[size_t(asked) < s.size() - 1 ? asked++ : s.size() - 1] - '0');
    }
    const char *GetApplicationsErrorNameFromEnum(EVRApplicationError) { return ""; }
};
enum EVREventType { VREvent_Quit = 700 };
struct VREvent_t { uint32_t eventType; };
typedef uint32_t TrackedDeviceIndex_t;
static const TrackedDeviceIndex_t k_unTrackedDeviceIndexInvalid = 0xffffffff;
enum ETrackedControllerRole { TrackedControllerRole_RightHand = 2 };
struct IVRSystem {
    bool PollNextEvent(VREvent_t *e, uint32_t) { e->eventType = VREvent_Quit; return getenv("QUIT") != nullptr; }
    TrackedDeviceIndex_t GetTrackedDeviceIndexForControllerRole(ETrackedControllerRole) { return controller() ? 1 : k_unTrackedDeviceIndexInvalid; }
    bool IsTrackedDeviceConnected(TrackedDeviceIndex_t i) { return i == 1 && controller(); }
};
inline IVRSystem *VRSystem() { static IVRSystem s; return &s; }
enum EVRSettingsError { VRSettingsError_None };
struct IVRSettings {
    void RemoveKeyInSection(const char *s, const char *k, EVRSettingsError *e) { said(std::string("unset ") + s + "/" + k); *e = VRSettingsError_None; }
};
inline IVRSettings *VRSettings() { static IVRSettings s; return getenv("GONE") ? nullptr : &s; }
inline void VR_Init(EVRInitError *e, EVRApplicationType) { *e = VRInitError_None; }
inline void VR_Shutdown() {}
inline const char *VR_GetVRInitErrorAsEnglishDescription(EVRInitError) { return ""; }
// GONE: SteamVR has ended since VR_Init
inline IVROverlay *VROverlay() { static IVROverlay o; return getenv("GONE") ? nullptr : &o; }
inline IVRApplications *VRApplications() { static IVRApplications a; return &a; }
}
"""


@posix
def test_vrdash_presses_the_button_only_on_an_open_dashboard_and_names_a_game(build_native, tmp_path):
    (tmp_path / "openvr.h").write_text(FAKE_OPENVR)
    press = tmp_path / "press"
    vrdash = Path(ROOT, "src/steamvr-quest1/vrdash.cpp")
    exe = build_native('#define Q1_CTRL_PRESS "%s"\n#include "%s"\n' % (press, vrdash), lang="c++", flags=["-pthread", "-I" + str(tmp_path)])
    log = tmp_path / "log"

    def run(*args, **more):
        log.write_text("")
        r = subprocess.run([exe, *args], env=dict(os.environ, LOG=str(log), PRESS=str(press), **more), capture_output=True, timeout=20)
        return r.returncode, log.read_text().splitlines()

    assert run("close")[0] == 0 and not press.exists()  # closed: the button would open it
    assert run("close", OPEN="1", AWAKE="1")[0] == 0 and press.read_text() == "right system 1 0.2\n"
    press.unlink()  # no controller awake: it comes first, and is heard then (2026-12-27)
    assert run("close", OPEN="1")[0] == 0 and press.read_text() == "right system 1 0.2\n"
    manifest = tmp_path / "m.vrmanifest"
    manifest.write_text('{"applications": [{"app_key": "steam.app.7"}]}')
    assert run("identify", "42", "steam.app.7", str(manifest)) == (0, ["remove %s" % manifest, "add %s" % manifest, "identify 42 steam.app.7"])
    assert run("identify", "42", "steam.app.7", str(manifest), KNOWN="1") == (0, ["identify 42 steam.app.7"])
    assert run("manifest", str(manifest)) == (0, ["remove %s" % manifest, "add %s" % manifest])
    manifest.write_text('{"applications": []}')  # the last game was uninstalled
    assert run("manifest", str(manifest)) == (0, ["remove %s" % manifest])
    assert run("forget", "steam.app.7") == (0, ["unset steam.app.7/preferredRefreshRate"])
    # SteamVR ends in the same second: an answer, not a crash (2026-12-26)
    assert run("end", "steam.app.7", GONE="1") == (0, ["cancel steam.app.7"])
    for args in (["forget", "steam.app.7"], ["close"], ["--wait", "1"], ["hide"]):
        assert run(*args, GONE="1") == (1, []), args
    # a game starts: SteamVR is told so until the application before it has ended; it is not Steam's program that asks (2.1 s each time)
    manifest.write_text('{"applications": [{"app_key": "steam.app.7"}]}')
    assert run("launch", "steam.app.7", str(manifest), SteamAppId="7") == (0, ["remove %s" % manifest, "add %s" % manifest, "launch steam.app.7"])
    assert run("launch", "steam.app.7", str(manifest), KNOWN="1", BUSY="3", WHY="112") == (0, ["launch steam.app.7"] * 4)
    assert run("launch", "steam.app.7", str(manifest), KNOWN="1", BUSY="1", WHY="106") == (0, ["launch steam.app.7"] * 2)
    assert run("launch", "steam.app.7", str(manifest), KNOWN="1", BUSY="9", WHY="104") == (1, ["launch steam.app.7"])
    # said again as long as SteamVR takes the application for started and it has no picture; not for a start that is gone, nor to a
    # SteamVR that ends or that does not hold it
    me = str(os.getpid())
    assert run("hold", "steam.app.7", me, SCENE="3") == (0, [])
    assert run("hold", "steam.app.7", me, SCENE="1100013") == (0, ["launch steam.app.7"] * 3)
    assert run("hold", "steam.app.7", me, SCENE="0") == (0, ["launch steam.app.7"] * 5)
    assert run("hold", "steam.app.7", me, SCENE="1", QUIT="1") == (0, [])
    assert run("hold", "steam.app.7", "999999999") == (0, [])
    assert run("hold", "steam.app.7", me, SCENE="0", BUSY="9", WHY="104") == (0, ["launch steam.app.7"])
    # it is over: the dashboard comes back, but not over the next application, nor when it is there
    assert run("end", "steam.app.7", SCENE="3320") == (0, ["cancel steam.app.7", "show"])
    assert run("end", "steam.app.7", SCENE="31") == (0, ["cancel steam.app.7"])
    press.unlink()
    assert run("end", "steam.app.7", OPEN="1") == (0, ["cancel steam.app.7"])


def test_nothing_a_player_sees_is_named_after_the_engines_source():
    """patches/16-name.patch: SteamVR's names of the program and its actions, the sound's stream, what a game may show."""
    patch = (GAMES / "patches/16-name.patch").read_text(encoding="utf-8")
    added = [line for line in patch.splitlines() if line.startswith("+") and not line.startswith("+++")]
    assert not [line for line in added if re.search('"[^"]*Venture', line)]
    for what in ('identity_name(info.applicationName', 'SDL_HINT_APP_NAME, "Encore"', '"Encore eye gaze"', '"Encore: '):
        assert any(what in line for line in added), what
    cli = (GAMES / "files/src/encore/cli.cpp").read_text(encoding="utf-8")
    assert '"ENCORE_GAME_NAME", "SDL_APP_NAME"' in cli and 'environment.push_back({"ENCORE_VR_KEY"' in cli
    # ownership is still what a start waits for: the credentials asked meanwhile are only used after it
    assert cli.index('Failure("not-owned", "Meta says') < cli.index("prepared.get()") < cli.index("process.spawn(engine")


def test_the_files_that_can_be_installed(setup, tmp_path):
    """The home folder (Downloads, what a PC copied) and USB storage, newest first; a ZIP or an APK and nothing else."""
    home, usb = tmp_path / "home", tmp_path / "media"
    for i, name in enumerate(["Downloads/old.apk", "Downloads/Port/port.ZIP", "a.apk", "Downloads/notes.txt",
                              "Downloads/empty.apk", ".local/share/x.apk", "a/b/c/deep.apk"]):
        p = home / name
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(b"" if "empty" in name else b"x" * (i + 1))
        os.utime(p, (1000 + i, 1000 + i))
    (usb / "stick").mkdir(parents=True)
    (usb / "stick/s.apk").write_bytes(b"s")
    os.utime(usb / "stick/s.apk", (500, 500))
    found = setup.files([(str(home), 2), (str(usb), 3), (str(tmp_path / "none"), 1)])
    assert [f["name"] for f in found] == ["a.apk", "Downloads/Port/port.ZIP", "Downloads/old.apk", "stick/s.apk"]
    assert found[0] == {"path": str(home / "a.apk"), "name": "a.apk", "size": 3}
    assert len(setup.files([(str(home), 2)], most=2)) == 2


@posix
def test_unity_registers_ovrplugin_without_a_device_on_a_loading_thread(build_native):
    """encore/unity_plugin.h: Eleven Table Tennis ended there (#284). Everybody else, and every other library, gets what it asks for."""
    exe = build_native('#include "encore/unity_plugin.h"\n#include <cassert>\n#include <thread>\n' + r"""
    int main() {
        const auto skipped = [](std::string_view symbol, std::string_view library, std::string_view asker, const char* thread) {
            bool out = false;
            std::thread([&] { prctl(PR_SET_NAME, thread); out = encore::registered_without_a_device(symbol, library, asker, encore::ThreadName()); }).join();
            return out;
        };
        assert(skipped("UnityPluginLoad", "libOVRPlugin.so", "libunity.so", "Loading.Preload"));
        assert(!skipped("UnityPluginLoad", "libOVRPlugin.so", "libunity.so", "UnityMain"));
        assert(!skipped("UnityPluginLoad", "libOculusXRPlugin.so", "libunity.so", "Loading.Preload"));
        assert(!skipped("ovrp_GetVersion", "libOVRPlugin.so", "libunity.so", "Loading.Preload"));
        assert(!skipped("UnityPluginLoad", "libOVRPlugin.so", "libOculusXRPlugin.so", "Loading.Preload"));
    }""", flags=("-std=c++20", "-I" + str(GAMES / "files/src"), "-lpthread"))
    subprocess.run([exe], check=True)
    patch = (GAMES / "patches/49-unity-plugin-load.patch").read_text(encoding="utf-8")
    assert "+      asker && encore::registered_without_a_device(name, l->soname(), asker->soname(), encore::ThreadName())) {" in patch


@posix
def test_the_copies_for_steamvr_have_the_ring_before_the_games(build_native):
    """encore/copy_ring.h: only the contexts made for the copies, only as the driver's library asks for them; a kgsl that says no is asked as before."""
    exe = build_native('#include "encore/copy_ring.h"\n#include <cassert>\n#include <cstdarg>\n' + r"""
    static int refuse, asked; static std::uint32_t last;
    extern "C" int ioctl(int, unsigned long request, ...) noexcept {
        va_list v; va_start(v, request); auto* c = va_arg(v, encore::copy_ring::KgslContext*); va_end(v);
        ++asked; last = c->flags;
        if (refuse && c->flags != 0x45080d2) { errno = EINVAL; return -1; }
        return 0;
    }
    int main() {
        using namespace encore::copy_ring;
        const int make = int(_IOWR(kKgsl, kNewContext, KgslContext)), other = int(_IOWR(kKgsl, 0x14, KgslContext));
        auto* call = reinterpret_cast<int (*)(int, int, void*)>(symbol("ioctl", "/system/vendor/lib64/libgsl.so"));
        assert(call && !symbol("ioctl", "/system/lib64/libc.so") && !symbol("open", "/system/vendor/lib64/libgsl.so") && !symbol(nullptr, nullptr));
        KgslContext c{0x45080d2, 0};
        assert(!call(3, make, &c) && c.flags == 0x45080d2);  // the game's own
        {
            const Making copies;
            assert(!call(3, other, &c) && c.flags == 0x45080d2);
            assert(!call(3, make, &c) && c.flags == 0x45040d2);
            c.flags = 0x45080d2; refuse = 1; asked = 0;
            assert(!call(3, make, &c) && asked == 2 && last == 0x45080d2 && c.flags == 0x45080d2);
        }
        refuse = 0;
        assert(!call(3, make, &c) && c.flags == 0x45080d2);
    }""", flags=("-std=c++20", "-I" + str(GAMES / "files/src"), "-I" + str(GAMES / "test")))
    subprocess.run([exe], check=True)
    code = (GAMES / "files/src/runtime/gfx/native_gles.cpp").read_text(encoding="utf-8")
    # libgsl is linked once, as the driver comes: later is too late
    assert code.index("hook(encore::copy_ring::symbol)") < code.index('"libEGL_adreno.so"}, std::pair')
    assert re.search(r"const encore::copy_ring::Making copies;\s+if \(!create_device_for_native_gles", code)


@posix
def test_the_thread_that_waits_for_frames_has_a_cpu_and_gives_it_to_no_other(build_native):
    """encore/frame_thread.h: what that thread starts has every CPU again, the engine's threads and the game's."""
    if len(os.sched_getaffinity(0)) < 2:
        pytest.skip("one CPU")
    exe = build_native('#include "encore/frame_thread.h"\n#include <cassert>\n#include <thread>\n' + r"""
    static int cpus() { cpu_set_t s; assert(!sched_getaffinity(0, sizeof(s), &s)); return CPU_COUNT(&s); }
    static void* of_the_game(void* before) { *static_cast<int*>(before) = cpus(); encore::any_cpu(); return reinterpret_cast<void*>(long(cpus())); }
    int main() {
        cpu_set_t s;
        assert(!sched_getaffinity(0, sizeof(s), &s));
        const int every = CPU_COUNT(&s);
        int last = CPU_SETSIZE - 1;
        while (!CPU_ISSET(last, &s)) --last;
        encore::any_cpu();
        assert(cpus() == every && !encore::frame_cpu.taken);
        assert(!encore::take_frame_cpu(CPU_SETSIZE - 1) && cpus() == every);  // no such CPU: nothing changes, and it may be asked again
        assert(encore::take_frame_cpu(last) && cpus() == 1 && sched_getcpu() == last);
        std::thread([&] { assert(cpus() == every); assert(!encore::take_frame_cpu(last)); assert(cpus() == every); }).join();
        pthread_attr_t own;  // a game's thread has attributes of its own: born on this CPU, freed as it starts
        pthread_attr_init(&own);
        pthread_attr_setstacksize(&own, 1 << 20);
        pthread_t t;
        int before = 0;
        void* after = nullptr;
        assert(!pthread_create(&t, &own, of_the_game, &before) && !pthread_join(t, &after));
        assert(before == 1 && long(after) == every && cpus() == 1);
        // the thread that ends the frames has another one, and what it starts has every CPU too
        int second = last - 1;
        while (!CPU_ISSET(second, &s)) --second;
        std::thread([&] {
            assert(encore::take_frame_cpu(second) && cpus() == 1 && sched_getcpu() == second);
            std::thread([&] { assert(cpus() == every && !encore::take_frame_cpu(second)); }).join();
            pthread_t u;
            assert(!pthread_create(&u, &own, of_the_game, &before) && !pthread_join(u, &after));
            assert(before == 1 && long(after) == every && cpus() == 1);
        }).join();
    }""", flags=("-std=c++20", "-I" + str(GAMES / "files/src"), "-lpthread"))
    subprocess.run([exe], check=True)
    patch = (GAMES / "patches/21-frame-threads.patch").read_text(encoding="utf-8")
    assert re.search(r"^\+.*encore::any_cpu\(\)", patch, re.M) and re.search(r"^\+  platform::frame_thread\(platform::FrameWork::waits\);", patch, re.M)
    assert re.search(r"^\+  platform::frame_thread\(platform::FrameWork::ends\);", patch, re.M)
    # the CPU it takes is the one that q1-cpuset clears (device/holo-cpuset.sh), and its path unit is told
    cpuset = Path(ROOT, "device/holo-cpuset.sh").read_text(encoding="utf-8")
    assert re.search(r"kFrameCpu = 7, kDrawCpu = 6;", (GAMES / "files/src/encore/frame_thread.h").read_text(encoding="utf-8"))
    assert "\nDRAW_CPU = 6\n" in cpuset and "/encore-game" in patch and "PathChanged=/run/user/1000/encore-game" in cpuset


@posix
def test_a_game_that_draws_for_long_keeps_every_vsync(build_native):
    """encore/next_frame.h against a host that lets a frame begin once a period, after the end of the one before: a frame that
    ends just after that moment took two periods. Beside the drawing it takes one, and only a quick game waits in turn."""
    exe = build_native('#include "encore/next_frame.h"\n#include <cassert>\n#include <chrono>\n' + r"""
    using namespace std::chrono;
    constexpr auto period = milliseconds(22);  // twice the headset's, for a busy PC
    static steady_clock::time_point zero;
    static void sleep_to(steady_clock::time_point t) { std::this_thread::sleep_until(t); }
    // the host: back at the next multiple of the period
    static int host_wait() { const auto n = (steady_clock::now() - zero) / period + 1; sleep_to(zero + n * period); return int(n); }
    int main() {
        using encore::Drawing;
        constexpr std::int64_t hz72 = 13'888'889, hz90 = 11'111'111, hz104 = 9'615'385;
        auto draws = [](Drawing& d, std::int64_t ns, int frames) { for (int i = 0; i < frames; ++i) d.took(ns); };
        Drawing d;
        assert(!d.goes_on(hz90) && !d.goes_on(0));  // nothing known yet
        draws(d, 2'000'000, 40);
        assert(!d.goes_on(hz90));
        draws(d, 900'000'000, 1), draws(d, 2'000'000, 40);  // a hitch alone wears off
        assert(!d.goes_on(hz90));
        // Beat Saber's song and what a full GPU makes of it: beside the wait at every rate, also when a frame needs more than a period
        for (auto period : {hz72, hz90, hz104}) for (std::int64_t ns : {11'650'000, 13'700'000, 20'000'000}) { Drawing song; draws(song, ns, 40); assert(song.goes_on(period)); }
        draws(d, 12'000'000, 40);
        assert(d.goes_on(hz90));
        draws(d, 4'500'000, 40);
        assert(d.goes_on(hz90));  // between the two marks: as before
        draws(d, 3'000'000, 40);
        assert(!d.goes_on(hz90));
        draws(d, 4'500'000, 40);
        assert(!d.goes_on(hz90));

        // back to the plain order: from the frame being drawn, once the host has begun it; never past a frame that is asked for
        static_assert(!encore::only_ahead(false, false, false) && !encore::only_ahead(true, true, true));
        static_assert(encore::only_ahead(true, true, false) && encore::only_ahead(true, false, true) && encore::only_ahead(true, false, false));

        encore::NextFrame<int> next;
        assert(!next.asked() && !next.take() && !next.look());
        next.drain(), next.cancel();
        zero = steady_clock::now();
        auto from = steady_clock::now();
        for (int i = 0; i < 20; ++i) { host_wait(); std::this_thread::sleep_for(milliseconds(24)); }
        const auto plain = steady_clock::now() - from;
        assert(plain > 38 * period);  // two periods each
        from = steady_clock::now();
        assert(next.ask(host_wait) && !next.ask(host_wait));
        for (int i = 0; i < 20; ++i) {
            std::this_thread::sleep_for(milliseconds(24));
            const auto n = next.take();
            assert(n && !next.asked());
            next.ask(host_wait);
        }
        assert(steady_clock::now() - from < 31 * period);
        // never more than one frame under way: a quick game is held to the host's rate
        next.drain();
        assert(!next.asked());
        int last = 0;
        for (int i = 0; i < 5; ++i) { next.ask(host_wait); const int n = *next.take(); assert(n > last); last = n; }
        // whoever waits goes on when the session is lost, and the host's call is waited for before it ends
        bool back = false;
        next.ask([&] { std::this_thread::sleep_for(milliseconds(200)); back = true; return 1; });
        std::thread([&] { std::this_thread::sleep_for(milliseconds(20)); next.cancel(); }).detach();
        assert(!next.take() && !back);
        next.drain();
        assert(back && !next.asked() && next.ask([] { return 7; }) && *next.take() == 7);
    }""", flags=("-std=c++20", "-I" + str(GAMES / "files/src"), "-lpthread"))
    subprocess.run([exe], check=True, timeout=60)


def added(name):
    text = (GAMES / "patches" / name).read_text(encoding="utf-8")
    return "\n".join(line[1:] for line in text.splitlines() if line.startswith("+") and not line.startswith("+++"))


def test_the_next_frame_is_asked_for_once_and_met_by_its_end():
    """patches/23: a second wait of the host's for one frame never returns. So it is asked for only when the game has not gone to the
    host itself, and the end of a frame that was begun ahead takes the answer before SteamVR is given the pictures."""
    code = added("23-draw-while-waiting.patch")
    assert "const bool ahead_next = ahead_waited || (!pending_wait && !wait_in_progress && ahead_wanted());" in code
    assert "if (XR_SUCCEEDED(result) && ahead_next) ask_next_frame(async ? host_waiter : nullptr);" in code
    assert "next_frame.drain();" in code and "next_frame.cancel();" in code  # a session that ends, or is lost, leaves nobody waiting
    assert code.index("next_frame.take()") < code.index("ahead_info.displayTime = host->frame.predictedDisplayTime")


def test_the_garbage_of_the_start_is_not_left_for_the_first_song():
    """patches/24: it was collected a minute later, out of zram, 13 to 15 s into the first song: 1.2 s without a frame (2026-12-25)."""
    code = added("24-java-garbage.patch")
    assert "ForceGarbageCollection()" in code and "java::collect_start_garbage();" in code and "once.exchange(true)" in code
    assert '"-XX:MaxHeapFreeRatio=40"' in code


def test_the_first_picture_does_not_stand_still_under_the_start_s_garbage():
    """patches/24: collected at the first picture, that one stood still for 0.4 to 2.5 s (2026-12-30). It begins with the session, seconds before,
    and the first picture is not handed over while it runs, for 3 s at most; nobody waits for it with the session's lock held."""
    code = added("24-java-garbage.patch")
    assert 'log::info("xr", "Host xrBeginSession result={}", int(result)), java::collect_start_garbage();' in code
    assert code.count("collect_start_garbage()") == 3 and "frame_index == 1" not in (GAMES / "patches/24-java-garbage.patch").read_text(encoding="utf-8")
    wait = code[code.index("if (!frame_index) {"):]
    assert wait.index("mutex.unlock();") < wait.index("java::await_start_garbage();") < wait.index("mutex.lock();")
    assert "start_done.wait_for(lock, std::chrono::seconds(3)" in code


@posix
def test_a_start_cut_short_does_not_lose_the_eye_size(build_native):
    """encore/eye_size.h, Beat Saber's own case played back: known by 1.206, started, ended while it showed its start (1008 wide),
    started again. It must be told some 1008 then and render 1216, not be told 1216 and ask for 1472, which SteamVR had no memory for."""
    exe = build_native('#include "encore/eye_size.h"\n#include <cassert>\n#include <cmath>\n' + r"""
    using namespace std::chrono;
    constexpr double whole = 1216;
    static std::optional<double> file;  // what is written down
    static std::mutex reading;
    static int under = 0;  // starts in a row that stayed under it
    static std::optional<double> read() { std::lock_guard l(reading); return file; }
    struct Start {  // the engine, from a game's start to its end
        std::optional<double> known = read();
        int less = under;
        double told = std::round(whole / known.value_or(1));
        encore::EyeSize size;
        explicit Start(milliseconds patience = milliseconds(300)) : size(patience) {}
        double renders(double multiple) {
            const double wide = std::round(told * multiple), learned = wide / told;
            size.learned(learned, known, less, [learned] { std::lock_guard l(reading); file = learned; under = 0; },
                         [](int starts) { std::lock_guard l(reading); under = starts; });
            return wide;
        }
    };
    static bool near(std::optional<double> a, double b) { return a && std::fabs(*a - b) < 0.002; }
    int main() {
        { Start first; assert(first.told == 1216 && first.renders(1.0) == 1216); assert(near(read(), 1.0));
          assert(first.renders(1.206) == 1466 && near(read(), 1.206)); }  // nothing was known: too large, once
        { Start cut{hours(1)}; assert(cut.told == 1009 && cut.renders(1.0) == 1009); assert(near(read(), 1.206)); }  // its process ends here, its wait with it
        { Start again; assert(again.told == 1009 && again.renders(1.0) == 1009 && again.renders(1.206) == 1217); }
        std::this_thread::sleep_for(milliseconds(500));
        assert(near(read(), 1.206));  // the small picture's turn is over
        // left standing at its start, with nobody to press on: once, twice, and played in between
        for (int i = 0; i < 2; ++i) { Start left; left.renders(1.0); std::this_thread::sleep_for(milliseconds(500)); assert(near(read(), 1.206)); }
        { Start played; assert(played.renders(1.0) == 1008 && played.renders(1.206) == 1216); }
        for (int i = 0; i < 2; ++i) { Start left; left.renders(1.0); std::this_thread::sleep_for(milliseconds(500)); assert(near(read(), 1.206)); }
        { Start smaller; smaller.renders(1.0); std::this_thread::sleep_for(milliseconds(500)); }  // the third in a row: the game has changed
        assert(near(read(), 1.0));
    }""", flags=("-std=c++20", "-I" + str(GAMES / "files/src"), "-lpthread"))
    subprocess.run([exe], check=True)
    assert "size.learned(record.multiplier, p.start ? std::optional(p.start->multiplier)" in added("25-eye-size-of-a-start.patch")


def test_games_run_at_the_headsets_own_rate():
    """72 frames a second at the most, at 90 Hz too, until 2026-12-24."""
    assert "VENTURE_FRAME_RATE" not in (GAMES / "files/src/encore/cli.cpp").read_text(encoding="utf-8")


def test_a_game_that_stands_still_in_its_collector_is_ended_and_started_again_once(build_native):
    """encore/still.h: all stopped threads and the main one where they were 6 s before, the main one waiting. Nothing else is a standstill:
    not a load without frames, not a long collection, not the dashboard. And encore-cli starts it again once, if it was only starting."""
    exe = build_native('#include "encore/still.h"\n#include "encore/outcome.h"\n#include <cassert>\n' + r"""
    using encore::GuestPlace, encore::Still;
    int main() {
        const GuestPlace main_waits{1000, 0x6a00fa2298, 0x55c1500860, true, false, true}, held{1040, 0x6a00ee6070, 0x56bf6015b0, false, true, true};
        const std::vector<GuestPlace> stuck{{1, 0, 0}, main_waits, {1001, 1, 2, false, false, true}, held};
        auto after = [](std::vector<GuestPlace> a, std::vector<GuestPlace> b, int seconds = 20, bool excluded = false) {  // when it says so, or -1
            Still s;
            assert(!s.poll(0, 500, false, [] { return std::vector<GuestPlace>{}; }));
            for (int t = 0; t <= seconds; ++t) if (s.poll(t, 500, excluded, [&] { return t < 9 ? a : b; })) {
                assert(!s.poll(t + 60, 500, excluded, [&] { return b; }));  // once
                return t;
            }
            return -1;
        };
        assert(after(stuck, stuck) == 12);
        assert(after(stuck, stuck, 11) == -1 && after(stuck, stuck, 60, true) == -1);
        auto other = stuck;
        other[2].pc = 9;  // a thread that nobody stopped goes on: no sign of life of the game's
        assert(after(stuck, other) == 12);
        auto works = stuck;
        works[1].waiting = false;  // a collection that takes long
        assert(after(works, works, 60) == -1);
        auto moves = stuck;
        moves[1].sp -= 64;
        assert(after(stuck, moves, 17) == -1);
        const std::vector<GuestPlace> loads{main_waits, {1001, 1, 2, false, false, true}};  // nobody stopped: a load, a dialogue
        assert(after(loads, loads, 60) == -1 && after({}, {}, 60) == -1);
        Still s;  // frames come: from the beginning
        std::uint64_t frames = 1;
        for (int t = 0; t < 200; ++t) assert(!s.poll(t, frames += t % 5 == 0, false, [&] { return stuck; }));
        using encore::Outcome;
        assert(Outcome::again(Outcome::kStandsStill, 40, 1) && !Outcome::again(Outcome::kStandsStill, 40, 2));
        assert(!Outcome::again(Outcome::kStandsStill, 600, 1) && !Outcome::again(0, 40, 1) && !Outcome::again(1, 40, 1));
    }""", flags=("-std=c++20", "-I" + str(GAMES / "files/src")))
    subprocess.run([exe], check=True)
    cli = (GAMES / "files/src/encore/cli.cpp").read_text(encoding="utf-8")
    loop = cli[cli.index("for (int starts = 1;; ++starts)"):]
    # not after the player closed it, and the failed start's log is kept
    assert loop.index("if (stopping || !encore::Outcome::again(") < loop.index("library::rotate_log(log)") < loop.index("runtime_failure_tail")


@posix
def test_pictures_with_a_colour_scale_are_drawn_in_one(build_native):
    """encore/one_picture.h: two pictures over the eyes, one of them with a colour scale, are drawn in one; a transparent one is left out."""
    exe = build_native('#include "encore/one_picture.h"\n#include <cassert>\n#include <initializer_list>\n' + r"""
    struct V { float x, y, z, w; };
    struct H { std::int32_t type; V color_scale; std::int32_t src_blend, dst_blend; };
    int main() {
        const H scene{1, {1, 1, 1, 1}, 1, 0}, over{1, {1, 1, 1, 1}, 1, 5}, half{1, {.5f, .5f, .5f, .5f}, 1, 5}, gone{1, {0, 0, 0, 0}, 1, 5};
        const H added{1, {1, 1, 1, 0}, 1, 5}, plain_gone{1, {1, 1, 1, 0}, 2, 5}, inverse{1, {1, 1, 1, 1}, 5, 2}, dark{1, {.2f, .2f, .2f, 1}, 1, 0}, menu{3, {0, 0, 0, 0}, 1, 5};
        auto fades = [](std::initializer_list<const H*> l) { return encore::one_picture(l.begin(), std::uint32_t(l.size())); };
        assert(encore::unseen(gone) && encore::unseen(plain_gone));
        // its colour is added, it covers what is below, or it is no picture for the eyes: it stays
        assert(!encore::unseen(added) && !encore::unseen(H{1, {0, 0, 0, 0}, 1, 0}) && !encore::unseen(menu) && !encore::unseen(half));
        assert(fades({&scene, &half}) && fades({&scene, &inverse}) && fades({&dark, &over}));
        const H twice{1, {2, 2, 2, 1}, 1, 5}, menus{1, {1, 1, 1, 1}, 2, 5};  // Phantom: Covert Ops
        assert(fades({&twice, &menus}));
        // one picture alone, two that SteamVR takes as they are, a transparent fade, and a menu over the scene: as before
        assert(!fades({&half}) && !fades({&scene, &over}) && !fades({&scene, &gone}) && !fades({&scene, &menu}) && !fades({nullptr}));
    }""", flags=("-std=c++20", "-I" + str(GAMES / "files/src")))
    subprocess.run([exe], check=True)


# --- performance reports (docs/game-reports.md)
def test_reports_go_to_the_projects_server_and_nothing_else_names_another():
    """The address is a constant of the program: encore-cli gives Reporting no other, and no variable or file is read for one."""
    cli = (GAMES / "files/src/encore/cli.cpp").read_text(encoding="utf-8")
    assert re.findall(r"encore::Reporting \w+(?:\(([^)]*)\))", cli) and set(re.findall(r"Reporting(?: \w+)?\(([^)]*)\)", cli)) == {"here.data"}
    send = (GAMES / "files/src/encore/perf_send.h").read_text(encoding="utf-8")
    play = (GAMES / "files/src/encore/perf_play.h").read_text(encoding="utf-8")
    assert 'kReportsUrl = "https://nicalay2.fr/EncoreAPI";' in send and "getenv" not in send + play
    # no test sends there: each gives Reporting an address of its own, but for the one look at the constant
    test = (GAMES / "test/test_perf.cpp").read_text(encoding="utf-8")
    args = re.findall(r"Reporting(?: \w+)?\(([^)]*)\)", test)
    assert [a for a in args if "," not in a] == ['tmp / "real"'] and "const Reporting off(data, \"\");" in test
    # nobody can delete reports over the network: the project does it, by the number the About page shows
    assert "forget" not in send + play + cli
    # the engine counts only into the file that this start named: another one's ENCORE_PERF is taken away
    assert 'removed.push_back("ENCORE_PERF")' in cli and 'variables.push_back({"ENCORE_PERF", perf})' in cli


@pytest.mark.skipif(os.name == "nt", reason="the engine's report lives in shared memory (sys/mman.h), the headset's alone")
def test_the_engine_counts_a_games_pictures_for_its_report(build_native):
    """What patch 36 adds to the engine's session, built with stand-ins for OpenXR: a picture while SteamVR's focus is elsewhere
    is not the game's, the eye's size is the game's own, and hands or controllers are what it mostly had."""
    patch = (GAMES / "patches/36-perf-reports.patch").read_text(encoding="utf-8")
    added = "".join(line[1:] + "\n" for line in patch.splitlines() if line.startswith("+") and not line.startswith("+++"))
    counting = added[:added.index("void count_picture")] + added[added.index("void count_picture"):added.index("\n}\n", added.index("void count_picture")) + 3]
    counting = counting.replace('#include "encore/perf.h"\n#include "xr/openvr_devices.h"\n', "")
    assert "if (encore::Perf* perf = encore::perf_here()) count_picture(*perf, now, period, *info);" in added
    exe = build_native(r"""
    #include <array>
    #include <atomic>
    #include <cassert>
    #include "encore/perf.h"
    struct XrExtent2Di { int width, height; };
    struct XrView { struct { struct { XrExtent2Di extent; } imageRect; } subImage; };
    enum { XR_TYPE_COMPOSITION_LAYER_PROJECTION = 35 };
    struct XrCompositionLayerBaseHeader { int type; };
    struct XrCompositionLayerProjection { int type; unsigned viewCount; const XrView* views; };
    struct XrFrameEndInfo { unsigned layerCount; const XrCompositionLayerBaseHeader* const* layers; };
    std::array<bool, 3> devices{true, false, false};
    namespace venture::xr { std::array<bool, 3> openvr_free_hands() { return devices; } }
    """ + counting + r"""
    int main() {
      XrView view{};
      view.subImage.imageRect.extent = {1216, 1344};
      const XrCompositionLayerProjection layer{XR_TYPE_COMPOSITION_LAYER_PROJECTION, 1, &view};
      const XrCompositionLayerBaseHeader* layers[] = {reinterpret_cast<const XrCompositionLayerBaseHeader*>(&layer)};
      const XrFrameEndInfo info{1, layers};
      encore::Perf perf;
      const std::int64_t period = 13888889;
      std::int64_t now = 1000000;
      const auto pictures = [&](int n) { while (n--) count_picture(perf, now += period, period, info); };
      pictures(1000);  // 10 s of loading are in there
      const auto counted = perf.frames;
      assert(counted > 0 && perf.eye_width == 1216 && perf.eye_height == 1344 && perf.input == 1 && perf.panel_hz == 72);
      perf_away = true, perf_broken = true;  // the dashboard
      view.subImage.imageRect.extent = {64, 64};
      pictures(100);
      assert(perf.frames == counted && perf.covered_ns == 100 * std::uint64_t(period) && perf.eye_width == 1216);
      perf_away = false, perf_broken = true;
      now += 60000000000;  // nothing came for a minute
      view.subImage.imageRect.extent = {1216, 1344};
      pictures(2);
      assert(perf.frames == counted + 1 && perf.longest_ns == std::uint64_t(period));
      devices = {true, true, true};
      pictures(256 * 2);
      assert(perf.input == 1);  // controllers for longer
      pictures(256 * 10);
      assert(perf.input == 2);
    }""", lang="c++", flags=["-std=c++20", "-I" + str(GAMES / "files/src")])
    subprocess.run([exe], check=True, timeout=30)


def test_one_process_at_a_time_unpacks_a_game():
    """A game started right after its installation ended with "rename: No such file": the engine that prepares it and the one that starts it unpacked
    the same library to the same file (Mission: ISS, 2026-12-28)."""
    patch = (Path(ROOT) / "src/questgames/patches/52-one-unpacks.patch").read_text(encoding="utf-8")
    assert '+  FileLock turn(config.native_lib_dir.parent_path() / (config.abi + ".lock"));' in patch
