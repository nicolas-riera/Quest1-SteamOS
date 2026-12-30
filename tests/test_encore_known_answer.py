"""What the converter of a Quest game's Java code said, kept for the next start (docs/quest-games.md, "What a game's Java costs at its start"):
given again only while every file that it read and made is the same."""
import sys
from pathlib import Path

import pytest

from conftest import ROOT

ENCORE = Path(ROOT) / "src/questgames"
# the engine runs on the headset alone; macOS has the times of a file under names of its own
MAC = ["-Dst_mtim=st_mtimespec", "-Dst_ctim=st_ctimespec"] if sys.platform == "darwin" else []


@pytest.mark.skipif(sys.platform == "win32", reason="POSIX stat")
def test_an_answer_is_given_again_while_nothing_changed(build_native, tmp_path):
    exe = build_native(r"""
    #include "encore/known_answer.h"
    #include <cassert>
    #include <chrono>
    #include <thread>
    namespace fs = std::filesystem; using encore::KnownAnswer;
    void put(const fs::path& p, const char* text) { std::ofstream(p, std::ios::trunc) << text; std::this_thread::sleep_for(std::chrono::milliseconds(20)); }
    int main(int, char** v) {
        const fs::path d = v[1]; const std::string apk = d / "a.apk", java = d / "java", jar = d / "app.jar", report = d / "report.json";
        for (const auto& p : {apk, java, jar, report}) put(p, "one");
        auto game = [&](const char* name = "com.a") { return KnownAnswer(d / "encore-known", name, {java, apk}); };
        const std::string text = "{\"jar\":\"x\"}\n\n 2\n";
        auto known = [&] { const auto a = game().answer(); assert(!a || (a->code == 2 && a->text == text)); return bool(a); };
        auto keep = [&] { game().keep({2, text}, jar, report); };
        assert(!known());
        keep(); assert(known() && known());
        assert(!game("com.b").answer());
        for (const auto& p : {apk, java, jar, report}) {  // each of them: other contents of the same length, then gone
            const auto was = fs::last_write_time(p);
            put(p, "two"); fs::last_write_time(p, was);  // (an update that keeps the file's date)
            assert(!known()); keep(); assert(known());
            fs::remove(p); assert(!known()); keep(); assert(!known());
            put(p, "one"); assert(!known()); keep(); assert(known());
        }
        const auto asked = game();  // the game is updated while its code is converted
        put(apk, "new"); asked.keep({2, text}, jar, report); assert(!known());
        keep(); assert(known());
        fs::resize_file(d / "encore-known", 40); assert(!known());  // the headset went off as it was written
        put(d / "encore-known", ""); assert(!known());
    }""", flags=["-std=c++20", "-I" + str(ENCORE / "files/src")] + MAC)
    import subprocess
    subprocess.run([exe, tmp_path], check=True, timeout=30)


def test_certificates_are_all_there_or_written_again(build_native, tmp_path):
    """The Java code that writes them says nothing when it could not, so what it left is counted (encore/trust_written.h)."""
    import subprocess
    exe = build_native(r"""
    #include "encore/trust_written.h"
    int main(int, char** v) { return encore::trust_written(v[1], v[2]) ? 0 : 1; }""", flags=["-std=c++20", "-I" + str(ENCORE / "files/src")])
    bundle, folder = tmp_path / "bundle.pem", tmp_path / "folder"

    def whole():
        return subprocess.run([exe, bundle, folder], timeout=30).returncode == 0

    assert not whole()
    one = b"-----BEGIN CERTIFICATE-----\nQQ==\n-----END CERTIFICATE-----\n"
    bundle.write_bytes(one * 2)
    assert not whole()
    folder.mkdir()
    for i in range(4):
        assert not whole()
        (folder / ("%08x.0" % i)).write_bytes(one)
    assert whole()
    (folder / "00000003.0").write_bytes(b"")  # no room left on the storage
    assert not whole()


def test_the_engine_asks_it_first():
    patch = (ENCORE / "patches/58-known-conversion.patch").read_text(encoding="utf-8")
    added = [line[1:] for line in patch.splitlines() if line.startswith("+") and not line.startswith("+++")]
    assert any("known.answer()" in line for line in added) and any("known.keep(" in line for line in added)
