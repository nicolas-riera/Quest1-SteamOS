"""The handles that a 32-bit Quest game has for its libraries (docs/quest-games.md, "One library, one handle")."""
import subprocess
from pathlib import Path

from conftest import ROOT

ENCORE = Path(ROOT) / "src/questgames"


def test_one_library_has_one_handle(build_native):
    exe = build_native(r"""
    #include <cassert>
    #include "encore/open_libraries.h"
    int main() {
        encore::OpenLibraries open; int a, b, c; std::uint32_t next = 100;
        const auto make = [&] { return next++; };
        const auto first = open.opened(&a, make);
        assert(first == 100 && open.opened(&b, make) == 101 && open.opened(&a, make) == first);  // Java's, C#'s
        assert(!open.closed(&a) && open.opened(&a, make) == first);  // one of them closed: the other's holds, and a new one is the same
        assert(!open.closed(&a) && open.closed(&a));                 // the last
        assert(open.opened(&a, make) == 102);                        // the engine may have another library at that address now
        assert(open.opened(&next, [] { return 0u; }) == 0 && open.opened(&next, make) == 103);
        assert(open.closed(&c));                                     // one that it never saw
    }""", flags=["-std=c++20", "-I" + str(ENCORE / "files/src")])
    subprocess.run([exe], check=True, timeout=20)


def test_dlopen_and_dlclose_ask_it():
    patch = (ENCORE / "patches/54-one-handle.patch").read_text(encoding="utf-8")
    added = [line[1:].strip() for line in patch.splitlines() if line.startswith("+") and not line.startswith("+++")]
    assert any("open_libraries.opened(l," in line for line in added) and any("open_libraries.closed(library)" in line for line in added)


def test_a_library_without_its_first_function_is_not_there(build_native):
    exe = build_native(r"""
    #include <cassert>
    #include "encore/absent_library.h"
    int main() {
        const auto none = [](std::string_view) { return false; }; const auto all = [](std::string_view) { return true; };
        assert(encore::absent_library("libaaudio.so", none));
        assert(encore::absent_library("libaaudio.so", [](std::string_view f) { return f == "AAudioStream_isMMapUsed"; }));  // what it has of it
        assert(!encore::absent_library("libaaudio.so", all));  // the day that the engine has it for these games too
        assert(!encore::absent_library("libOpenSLES.so", none) && !encore::absent_library("libfmod.so", none));
    }""", flags=["-std=c++20", "-I" + str(ENCORE / "files/src")])
    subprocess.run([exe], check=True, timeout=20)
    patch = (ENCORE / "patches/56-absent-library.patch").read_text(encoding="utf-8")
    assert "encore::absent_library(l->soname()," in patch and "callable_symbol(f)" in patch
