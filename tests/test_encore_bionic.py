"""What a Quest game calls of Android's C library that the engine did not have (src/questgames/patches/69-more-of-bionic.patch), and the
tool that finds such calls in the games themselves (tools/headset-dev/questgames/missing.py). The calls are made for real by
tools/vm/gamecalls.sh: the engine in QEMU, too much for here."""
import importlib.util
import re
import struct
import subprocess
import zipfile
from pathlib import Path

import pytest

from conftest import ROOT

GAMES = Path(ROOT, "src/questgames")
PATCH = GAMES / "patches/69-more-of-bionic.patch"


def test_the_kinds_of_a_number_are_androids(build_native):
    exe = build_native('#include "encore/float_class.h"\n' + r"""
    #include <cassert>
    #include <cmath>
    #include <limits>
    #include <random>
    static int android(int c) {
      return c == FP_INFINITE ? 1 : c == FP_NAN ? 2 : c == FP_NORMAL ? 4 : c == FP_SUBNORMAL ? 8 : 16;
    }
    template <class T> void check(T x) {
      assert(encore::float_class(x) == android(std::fpclassify(x)));
      assert(encore::float_class(-x) == android(std::fpclassify(x)));
    }
    template <class T> void edges() {
      using L = std::numeric_limits<T>;
      for (T x : {T(0), T(1), L::min(), L::max(), L::denorm_min(), std::nextafter(L::min(), T(0)), L::infinity(), L::quiet_NaN()}) check(x);
    }
    int main() {
      edges<float>();
      edges<double>();
      std::mt19937_64 random(1);
      for (int i = 0; i < 1000000; ++i) {
        const auto bits = random();
        // a quarter each with no exponent and with a full one, which few numbers have
        const auto exponent = i % 4 == 0 ? 0 : i % 4 == 1 ? 0x7ffull : bits >> 52 & 0x7ff;
        check(std::bit_cast<double>((bits & 0x800fffffffffffffull) | exponent << 52));
        check(std::bit_cast<float>(std::uint32_t(bits)));
      }
      // 128 bits, low half and high half: 1, the least one, none, infinite, not a number (by its low half alone)
      assert(encore::float_class(0, 0x3fff000000000000) == 4 && encore::float_class(1, 0) == 8 && encore::float_class(0, 1ull << 63) == 16);
      assert(encore::float_class(0, 0xffff000000000000) == 1 && encore::float_class(1, 0x7fff000000000000) == 2);
    }""", flags=["-std=c++20", "-I" + str(GAMES / "files/src")])
    subprocess.run([exe], check=True, timeout=30)


def test_each_new_call_is_made_by_the_game_in_the_machine():
    """What the patch gives a name to is called by guest_libc_test.c, and a 32-bit game has it too, or it is said here why not."""
    patch = PATCH.read_text(encoding="utf-8")
    added = "\n".join(line[1:] for line in patch.splitlines() if line.startswith("+") and not line.startswith("+++"))
    given = set(re.findall(r'\bB\("(\w+)"', added)) | set(re.findall(r'add_data\("(\w+)"', added)) | set(re.findall(r'\(lib, "(\w+)"', added))
    for names in re.findall(r"for \(const char\* name : \{([^}]*)\}\) bind", added):
        given |= set(re.findall(r'"(\w+)"', names))
    described = set(re.findall(r'\{"lib[cm]\.so", "(\w+)", ', added))
    assert len(given) > 25 and len(described) > 30
    called = (GAMES / "test/guest_libc_test.c").read_text(encoding="utf-8").split("int vtest_main")[1]
    # another name of the same function, one line further in the patch
    same = {"isnormalf", "isfinitel", "isnormall", "__isnormal", "__ppoll64_chk", "vwarn", "vwarnx"}
    for name in (given | described) - same - {"android_set_abort_message"}:
        assert re.search(r"\b%s\b" % name, called), name
    # not there in 32 bits: a long double is a double; ppoll() has another timespec
    only64 = {n for n in given if n.endswith("l") and n != "__isnormal" and n != "isnormal"} | {"__ppoll_chk", "__ppoll64_chk"}
    assert given - only64 - described == {"in6addr_any", "in6addr_loopback"}  # data needs no description


def elf(names, wide=True):
    """A library with a table of symbols and nothing else: {name: (is it there, is it weak)}."""
    strings, table = b"\0", bytes(24 if wide else 16)
    for name, (there, weak) in names.items():
        info, at, section = (2 if weak else 1) << 4 | 2, len(strings), 1 if there else 0
        strings += name.encode() + b"\0"
        table += struct.pack("<IBBHQQ", at, info, 0, section, 0, 0) if wide else struct.pack("<IIIBBH", at, 0, 0, info, 0, section)
    head = 64 if wide else 52
    entry = "<IIQQQQIIQQ" if wide else "<IIIIIIIIII"
    sections = struct.pack(entry, *[0] * 10) + struct.pack(entry, 0, 11, 0, 0, head, len(table), 2, 0, 0, 0) \
        + struct.pack(entry, 0, 3, 0, 0, head + len(table), len(strings), 0, 0, 0, 0)
    start = bytearray(head)
    start[:5] = b"\x7fELF" + (b"\2" if wide else b"\1")
    struct.pack_into("<Q" if wide else "<I", start, 0x28 if wide else 0x20, head + len(table) + len(strings))
    struct.pack_into("<HH", start, 0x3A if wide else 0x2E, len(sections) // 3, 3)
    return bytes(start) + table + strings + sections


@pytest.mark.parametrize("wide", [True, False])
def test_what_a_game_would_miss_is_read_from_its_apk(tmp_path, capsys, wide):
    spec = importlib.util.spec_from_file_location("missing", Path(ROOT, "tools/headset-dev/questgames/missing.py"))
    tool = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(tool)
    folder = "lib/arm64-v8a/" if wide else "lib/armeabi-v7a/"
    apk, engine = tmp_path / "game.apk", tmp_path / "engine"
    engine.write_bytes(b"\0malloc\0j0\0vrapi_Initialize\0")
    needs, there, weak = (False, False), (True, False), (False, True)
    with zipfile.ZipFile(apk, "w") as z:
        z.writestr(folder + "libgame.so", elf({"malloc": needs, "j0": needs, "of_the_other": needs, "warnx": needs, "may_be_absent": weak,
                                               "vrapi_New": needs, "AMEDIAFORMAT_KEY_MIME": needs}, wide))
        z.writestr(folder + "libother.so", elf({"of_the_other": there}, wide))
        # the game's own copy is not used: what it has, and what it needs, counts for nothing
        z.writestr(folder + "libvrapi.so", elf({"vrapi_New": there, "of_android_itself": needs}, wide))
        z.writestr("assets/not-a-library.so", b"")
    tool.main(str(engine), str(apk), str(tmp_path / "none.apk"))
    lines = capsys.readouterr().out.splitlines()
    assert lines[:2] == ["game.apk: ", "  libgame.so: vrapi_New warnx"] and "none.apk" in lines[2]
