"""An APK file that its owner brings to Encore (src/questgames/files/src/encore/sideload.h, docs/quest-games.md, "An APK file"): the
decisions alone everywhere, then the whole installation, with a made-up store, where the engine's source is (Venture's manifest and ZIP
readers are not in this repository: build.sh downloads them; ENCORE_TREE names the built tree, else WSL's usual one)."""
import os
import shutil
import subprocess
from pathlib import Path

import pytest

import apk_maker
from conftest import ROOT

SRC = Path(ROOT, "src/questgames/files/src")


def test_the_rules_of_an_apk(build_native):
    exe = build_native('#include "encore/sideload_rules.h"\n#include <cassert>\n#include <string_view>\n' + r"""
    using namespace encore::sideload;
    using std::string_view;
    int main() {
        assert(local_id("alvr.client.stable") && local_id("com.drbeef.quakequest") && !local_id("2448060205267927"));
        assert(!local_id("../etc") && !local_id("a..b") && !local_id(".a.b") && !local_id("a.b/c") && !local_id(""));
        // a ZIP's members stay where they are put
        assert(safe_member("game.apk") && safe_member("a/b..c/main.1.x.y.obb") && safe_member("./a"));
        for (string_view bad : {"../game.apk", "a/../../b", "a/..", "..", "/etc/x", "C:x", "a\\..\\b"}) assert(!safe_member(bad));
        assert(expansion_of("main.12.com.a.b.obb", "com.a.b") && expansion_of("patch.1.com.a.b.obb", "com.a.b"));
        for (string_view bad : {"main.com.a.b.obb", "main.1.com.a.bb.obb", "main.1.xcom.a.b.obb", "main.x.com.a.b.obb", "com.a.b.obb"})
            assert(!expansion_of(bad, "com.a.b"));
        // what a Quest 1 cannot run
        assert(!cpu_refusal(true, true, true) && !cpu_refusal(false, false, false));
        assert(string_view(cpu_refusal(false, true, false)) == "32-bit" && string_view(cpu_refusal(false, false, true)) == "cpu");
        assert(for_quest1(29, "") && for_quest1(26, "quest|quest2") && for_quest1(26, "all") && for_quest1(26, "Quest, quest2"));
        assert(!for_quest1(30, "quest") && !for_quest1(29, "quest2|quest3") && !for_quest1(29, "questpro"));
        // whose it is: what the store sells wants the account that owns it
        using L = Listing; using O = Owned;
        assert(!refusal(L::unknown, false, false, O::unreachable, true) && !refusal(L::free, false, false, O::unreachable, true));
        assert(!refusal(L::paid, true, true, O::unreachable, true) && !refusal(L::paid, false, true, O::yes, true));
        assert(string_view(refusal(L::paid, false, true, O::no, false)) == "not-owned");
        assert(string_view(refusal(L::paid, false, false, O::unreachable, false)) == "sign-in-first");
        assert(string_view(refusal(L::paid, false, true, O::unreachable, false)) == "offline");
        assert(string_view(refusal(L::unreachable, false, true, O::unreachable, true)) == "offline");
        assert(!refusal(L::unreachable, false, false, O::unreachable, false));
        assert(looks_sold("com.oculus.x", false) && looks_sold("org.a.b", true) && !looks_sold("org.a.b", false));
    }""", lang="c++", flags=["-std=c++20", "-I" + str(SRC)])
    subprocess.run([exe], check=True)


def test_a_32_bit_game_is_known_by_the_end_of_its_apk(build_native, tmp_path):
    """Before its download (encore-cli's details and install): two small reads, and no answer rather than a wrong one."""
    import io
    import zipfile
    exe = build_native('#include "encore/apk_end.h"\n#include <fstream>\n#include <iostream>\n' + r"""
    int main(int, char** argv) {
        std::ifstream in(argv[1], std::ios::binary);
        std::uint64_t size = std::stoull(argv[2]), asked = 0;
        int reads = 0;
        const auto code = encore::code_of_apk(size, [&](std::uint64_t offset, std::uint64_t length) {
            if (offset + length > size) std::exit(9);
            std::string bytes(length, 0);
            in.clear(), in.seekg(std::streamoff(offset)), in.read(bytes.data(), std::streamsize(length));
            bytes.resize(std::size_t(in.gcount()));
            return ++reads, asked += length, bytes;
        });
        const char* word = code ? code->refusal() : "unknown";
        std::cout << (word ? word : "runs") << " " << reads << " " << asked;
    }""", lang="c++", flags=["-std=c++20", "-I" + str(SRC)])

    def ask(*members, comment=b"", cut=0, more=b"", size=0):
        out = io.BytesIO()
        with zipfile.ZipFile(out, "w") as z:
            z.writestr("assets/data", b"x" * 300000)
            for name in members:
                z.writestr(name, b"x")
            z.comment = comment
        data = out.getvalue()
        data = data[:len(data) - cut] + more
        path = tmp_path / "a.apk"
        path.write_bytes(data)
        word, reads, asked = subprocess.run([exe, path, str(size or len(data))], check=True, capture_output=True, text=True, timeout=20).stdout.split()
        assert int(asked) < 65557 + (1 << 20)
        return word, int(reads)

    assert ask("lib/armeabi-v7a/libgame.so") == ("32-bit", 1)
    assert ask("lib/x86_64/libgame.so") == ("cpu", 1)
    assert ask("lib/armeabi-v7a/libgame.so", "lib/arm64-v8a/libgame.so") == ("runs", 1)
    assert ask("classes.dex", "lib/readme.txt") == ("runs", 1)  # no code of its own
    assert ask("lib/armeabi-v7a/libgame.so", comment=b"PK\x05\x06" + b"\0" * 40) == ("32-bit", 1)
    # as many files as a Unity game has: the list is longer than the first read
    many = ["assets/bin/Data/%032x" % i for i in range(3000)]
    assert ask(*many, "lib/armeabi-v7a/libgame.so") == ("32-bit", 2) and ask(*many, "lib/arm64-v8a/libgame.so") == ("runs", 2)
    for broken in (dict(cut=1), dict(cut=30), dict(more=b"xx"), dict(size=10)):
        assert ask("lib/armeabi-v7a/libgame.so", **broken)[0] == "unknown", broken
    assert ask("lib/armeabi-v7a/libgame.so", size=700000)[0] == "unknown"  # not the size Meta said


def test_the_end_of_the_apk_is_asked_before_the_download():
    cli = (SRC / "encore/cli.cpp").read_text(encoding="utf-8")
    install = cli[cli.index("\nint install("):cli.index("\nint remove(")]
    assert 0 < install.index("must_run_here(session, plan)") < install.index("manager.enqueue")
    assert "must_run_here(session, plan)" in cli[cli.index("\nint details("):cli.index("\nint install(")]


def libraries(*names):
    return not any(subprocess.run(["g++", "-E", "-x", "c++", "-"], input="#include <%s>\n" % n, text=True,
                                  capture_output=True).returncode for n in names)


@pytest.mark.skipif(not (shutil.which("g++") and shutil.which("openssl")), reason="g++ and openssl")
def test_an_apks_signature_is_checked_as_android_checks_it(tmp_path, build_native):
    if not libraries("openssl/pkcs7.h", "zlib.h"):
        pytest.skip("no headers of OpenSSL or zlib")
    exe = build_native('#include "encore/signature.h"\n#include <iostream>\n' + r"""
    int main(int, char** argv) {
        try { std::cout << encore::signature::certificate(argv[1]); }
        catch (const std::exception& e) { std::cerr << e.what(); return 1; }
    }""", lang="c++", flags=["-std=c++20", "-I" + str(SRC), "-lcrypto", "-lz"])

    def signer(data):
        (tmp_path / "x.apk").write_bytes(data)
        r = subprocess.run([exe, tmp_path / "x.apk"], capture_output=True, text=True)
        return r.stdout if r.returncode == 0 else None

    one, two = signer(apk_maker.apk(tmp_path, "one")), signer(apk_maker.apk(tmp_path, "two"))
    assert one and two and one != two and len(one) == 64
    # the older signature, of the same key: the same certificate, so an app may go from one to the other
    assert signer(apk_maker.apk(tmp_path, "one", scheme=1)) == one
    assert signer(apk_maker.apk(tmp_path, scheme=0)) is None  # not signed
    for scheme in (1, 2):
        signed = apk_maker.apk(tmp_path, scheme=scheme)
        at = signed.index(b"AndroidManifest.xml") + 30  # in that file's packed bytes
        assert signer(signed[:at] + bytes([signed[at] ^ 1]) + signed[at + 1:]) is None
    files = apk_maker.sign_v1(tmp_path, apk_maker.files_of())
    assert signer(apk_maker.zipped({**files, "assets/new": b"added after"})) is None
    assert signer(apk_maker.zipped({**files, "classes.dex": b"another"})) is None
    # a newer signature that somebody took out
    taken = apk_maker.sign_v1(tmp_path, apk_maker.files_of(), extra_sf="X-Android-APK-Signed: 2\r\n")
    assert signer(apk_maker.zipped(taken)) is None


def engine_tree():
    for tree in (os.environ.get("ENCORE_TREE"), "/root/q1games/root/q/work"):
        if tree and os.access(Path(tree, "tree/src/common/android/manifest.cpp"), os.R_OK):
            return Path(tree)
    return None


HARNESS = r"""
#include "encore/sideload.h"
#include <iostream>
using namespace encore::sideload;
// add|start DATA ARGS..., the store from the environment
int main(int argc, char** argv) {
    const auto env = [](const char* n) { const char* v = getenv(n); return std::string(v ? v : ""); };
    Store store;
    store.signed_in = !env("ACCOUNT").empty();
    store.library = [&](const std::string& p) { return env("LIBRARY") == p ? std::optional<std::string>("11111") : std::nullopt; };
    store.lookup = [&](const std::string& p) {
        std::cerr << "lookup " << p << "\n";
        const auto status = env("STATUS");
        return listed(status.empty() ? 404 : std::stol(status), env("BODY"), p);
    };
    store.owns = [&](const std::string& id) {
        std::cerr << "owns " << id << "\n";
        return env("OWNS") == "yes" ? Owned::yes : env("OWNS") == "no" ? Owned::no : Owned::unreachable;
    };
    const std::filesystem::path data = argv[2];
    try {
        if (std::string(argv[1]) == "start") {
            const auto* word = may_start(argv[3], argv[4], store);
            std::cout << (word ? word : "ok") << "\n";
            return 0;
        }
        const auto a = add(data, data / "games", {argv + 3, argv + argc}, store);
        std::cout << "ok " << a.id << " " << a.version << " " << a.bytes << " " << a.label << "\n";
    } catch (const Refusal& r) {
        std::cout << r.word << "\n";
        std::cerr << r.what() << "\n";
    }
}
"""


@pytest.fixture(scope="module")
def installer(tmp_path_factory):
    tree = engine_tree()
    if not tree or not shutil.which("g++") or not shutil.which("gcc"):
        pytest.skip("the engine's source is not here (ENCORE_TREE)")
    out = tmp_path_factory.mktemp("sideload")
    common = tree / "tree/src/common"
    miniz, json = tree / "deps/miniz-src", tree / "deps/nlohmann_json-src/include"
    flags = ["-std=c++23", "-I" + str(SRC), "-I" + str(tree / "tree/src"), "-I" + str(miniz), "-I" + str(tree / "deps/miniz-build"),
             "-I" + str(json)]
    for c in ("miniz", "miniz_zip", "miniz_tinfl", "miniz_tdef"):
        subprocess.run(["gcc", "-c", "-O1", "-I" + str(tree / "deps/miniz-build"), "-I" + str(miniz), miniz / (c + ".c"), "-o",
                        out / (c + ".o")], check=True)
    (out / "main.cpp").write_text(HARNESS)
    sources = [common / n for n in ("android/manifest.cpp", "android/archive.cpp", "android/axml.cpp", "android/dex.cpp", "paths.cpp",
                                    "log.cpp", "platform/posix/paths.cpp", "platform/posix/file_ops.cpp")]
    r = subprocess.run(["g++", *flags, out / "main.cpp", *[s for s in sources if s.exists()], *out.glob("*.o"), "-o", out / "x",
                        "-lcrypto", "-lz"], capture_output=True, text=True)
    assert r.returncode == 0, r.stderr[-6000:]
    return out / "x"


class Headset:
    def __init__(self, exe, folder):
        self.exe, self.data, self.files, self.keys = exe, folder / "data", folder / "files", folder / "keys"
        for f in (self.data, self.files, self.keys):
            f.mkdir()
        self.asked = ""

    def run(self, *args, **env):
        base = {"PATH": os.environ["PATH"], "HOME": str(self.data), "XDG_DATA_HOME": str(self.data), "VENTURE_DATA_DIR": str(self.data)}
        r = subprocess.run([self.exe, args[0], self.data, *args[1:]], env={**base, **env}, capture_output=True, text=True, timeout=60)
        assert r.returncode == 0, r.stdout + r.stderr
        self.asked = r.stderr
        return r.stdout.strip()

    def put(self, name, data):
        path = self.files / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)
        return path

    def apk(self, name="a.apk", **options):
        return self.put(name, apk_maker.apk(self.keys, **options))

    def installed(self, package="org.example.port"):
        home = self.data / "games" / package
        return sorted(str(p.relative_to(home)).replace(os.sep, "/") for p in home.rglob("*") if p.is_file()) if home.exists() else []


@pytest.fixture
def headset(installer, tmp_path):
    return Headset(installer, tmp_path)


PAID = dict(STATUS="200", BODY='{"packageName":"org.example.port","id":"99999999","priceOffsetNumerical":1999}')
FREE = dict(STATUS="200", BODY='{"packageName":"org.example.port","id":"99999999","priceOffsetNumerical":0,'
                               '"current_offer":{"price":{"offset_amount_numerical":0},"strikethrough_price":null}}')


def test_an_apk_is_installed_with_no_account(headset):
    """ALVR, a port: the store does not know it, and no account is asked for."""
    assert headset.run("add", headset.apk()) .startswith("ok org.example.port 1.2 ") and "owns" not in headset.asked
    assert headset.installed() == ["3/encore.json", "3/org.example.port.apk", "3/plan.json"]
    plan = (headset.data / "games/org.example.port/3/plan.json").read_text()
    assert '"source": "import"' in plan and '"appId": ""' in plan
    where = headset.data / "games/org.example.port/3"
    assert headset.run("start", where, "org.example.port") == "ok" and headset.asked == ""  # nor at its start
    # one the store knows as free
    headset.data = headset.data.parent / "data2"
    headset.data.mkdir()
    assert headset.run("add", headset.apk(), **FREE).startswith("ok") and "owns" not in headset.asked


def test_what_cannot_run_is_refused(headset):
    for options, word in ((dict(libs=["lib/armeabi-v7a/libgame.so"]), "32-bit"), (dict(libs=["lib/x86_64/libgame.so"]), "cpu"),
                          (dict(min_sdk=32), "newer-quest"), (dict(devices="quest2|quest3"), "newer-quest"),
                          (dict(vr=False), "not-vr"), (dict(code=0), "bad-apk"), (dict(package="nodots"), "bad-apk"),
                          (dict(scheme=0), "signature")):
        assert headset.run("add", headset.apk(**options)) == word, options
    assert headset.run("add", headset.put("junk.apk", b"not a zip")) == "bad-apk"
    assert not headset.installed() and not list((headset.data / "games").glob(".add-*"))
    # the other marks of a VR app
    for options in (dict(vr=False, headtracking=True), dict(vr=False, category=True),
                    dict(vr=False, libs=["lib/arm64-v8a/libvrapi.so"])):
        assert headset.run("add", headset.apk(**options)).startswith("ok"), options


def test_a_title_of_the_store_wants_the_account_that_owns_it(headset):
    a = headset.apk()
    assert headset.run("add", a, **PAID) == "sign-in-first"
    assert headset.run("add", a, ACCOUNT="1", OWNS="no", **PAID) == "not-owned" and "owns 99999999" in headset.asked
    assert headset.run("add", a, ACCOUNT="1", **PAID) == "offline"
    assert not headset.installed()
    assert headset.run("add", a, ACCOUNT="1", OWNS="yes", **PAID).startswith("ok")
    where = headset.data / "games/org.example.port/3"
    # and at each start
    assert headset.run("start", where, "org.example.port", ACCOUNT="1", OWNS="yes") == "ok" and "owns 99999999" in headset.asked
    assert headset.run("start", where, "org.example.port", ACCOUNT="1", OWNS="no") == "not-owned"
    assert headset.run("start", where, "org.example.port", ACCOUNT="1") == "offline"
    assert headset.run("start", where, "org.example.port") == "sign-in-first"
    # in the account's library: nothing else to ask
    assert headset.run("add", a, ACCOUNT="1", LIBRARY="org.example.port", **PAID).startswith("ok") and "owns" not in headset.asked


def test_without_an_answer(headset):
    with_platform = dict(libs=["lib/arm64-v8a/libgame.so", "lib/arm64-v8a/libovrplatformloader.so"])
    assert headset.run("add", headset.apk(**with_platform), STATUS="500") == "offline"
    assert headset.run("add", headset.apk(), STATUS="500").startswith("ok")
    where = headset.data / "games/org.example.port/3"
    assert headset.run("start", where, "org.example.port", STATUS="500") == "ok"
    # the store can be asked again: it turns out to be sold
    assert headset.run("start", where, "org.example.port", **PAID) == "sign-in-first"
    assert headset.run("start", where, "org.example.port", STATUS="500") == "sign-in-first"


def test_an_update_wants_the_same_certificate(headset):
    assert headset.run("add", headset.apk(who="one", code=3)).startswith("ok")
    assert headset.run("add", headset.apk(who="two", code=4)) == "certificate"
    assert headset.installed()[0].startswith("3/")
    assert headset.run("add", headset.apk(who="one", code=4, scheme=1)).startswith("ok")
    assert headset.installed() == ["4/encore.json", "4/org.example.port.apk", "4/plan.json"]
    # what came from the account's library is not replaced by a file
    plan = headset.data / "games/org.example.port/4/plan.json"
    plan.write_text('{"appId":"11111"}')
    assert headset.run("add", headset.apk(who="one", code=5)) == "from-library"


def test_the_expansion_files_go_beside_the_apk(headset):
    obb = "main.3.org.example.port.obb"
    want = ["3/encore.json", "3/" + obb, "3/org.example.port.apk", "3/plan.json"]
    # beside the APK in a folder of the package's name, as downloads lay them
    a = headset.apk("one/game.apk")
    headset.put("one/org.example.port/" + obb, b"o" * 1000)
    headset.put("one/org.example.port/main.3.another.app.obb", b"x")
    assert headset.run("add", a).startswith("ok") and headset.installed() == want
    # an update without one keeps it
    assert headset.run("add", headset.apk("two.apk", code=4)).startswith("ok")
    assert "4/" + obb in headset.installed() and (headset.data / "games/org.example.port/4" / obb).read_bytes() == b"o" * 1000
    shutil.rmtree(headset.data / "games/org.example.port")
    # a folder, chosen whole
    assert headset.run("add", a.parent).startswith("ok") and headset.installed() == want
    shutil.rmtree(headset.data / "games/org.example.port")
    # a ZIP of such a folder
    z = headset.put("game.zip", apk_maker.zipped({"Game/game.apk": apk_maker.apk(headset.keys), "Game/Android/obb/org.example.port/" + obb:
                                                  b"o" * 1000, "Game/readme.txt": b"r"}))
    assert headset.run("add", z).startswith("ok") and headset.installed() == want
    shutil.rmtree(headset.data / "games/org.example.port")
    # or named on the command line
    assert headset.run("add", headset.apk("three.apk"), headset.put("elsewhere/" + obb, b"o")).startswith("ok")
    assert headset.installed() == want


def test_a_zip_that_climbs_out_is_refused(headset):
    a = apk_maker.apk(headset.keys)
    for bad in ("../game.apk", "Game/../../out.obb", "/tmp/x"):
        z = headset.put("evil.zip", apk_maker.zipped({"Game/game.apk": a, bad: b"x"}))
        assert headset.run("add", z) == "bad-archive", bad
    assert not headset.installed() and not list(headset.data.rglob("out.obb"))
    two = headset.put("two.zip", apk_maker.zipped({"a.apk": a, "b.apk": a}))
    assert headset.run("add", two) == "several-apks"
    assert headset.run("add", headset.put("none.zip", apk_maker.zipped({"readme": b""}))) == "no-apk"
