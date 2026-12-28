"""What the path of a game's file costs (docs/quest-games.md, "What a file costs"): the short look says the same as the real paths."""
import subprocess
import sys
from pathlib import Path

import pytest

from conftest import ROOT

ENCORE = Path(ROOT) / "src/questgames"


@pytest.mark.skipif(sys.platform == "win32", reason="links of POSIX")
def test_a_link_below_the_games_folder_is_looked_at(build_native, tmp_path):
    exe = build_native(r"""
    #include <cassert>
    #include <fstream>
    #include <vector>
    #include "encore/inside.h"
    namespace fs = std::filesystem;
    bool contained(const fs::path& root, const fs::path& p) {  // as in hle/libc/vfs.cpp
        const auto r = fs::weakly_canonical(root), t = fs::weakly_canonical(p);
        auto a = r.begin(), b = t.begin();
        for (; a != r.end(); ++a, ++b) if (b == t.end() || *a != *b) return false;
        return true;
    }
    int main(int, char** v) {
        const fs::path top = v[1], game = top / "game";
        fs::create_directories(game / "a/b"); fs::create_directories(top / "other"); std::ofstream(game / "a/b/file") << 1; std::ofstream(top / "other/secret") << 1;
        fs::create_symlink(top / "other", game / "out"); fs::create_symlink(top / "other/secret", game / "a/leaf"); fs::create_symlink(game / "a", game / "in");
        fs::create_directory_symlink(game, top / "by-link");  // a link above, or the folder itself: the same for the file and for the folder
        using encore::no_link_below;
        for (const fs::path& root : {game, top / "by-link", fs::path(game.string() + "/")}) {
            for (const char* yes : {"a", "a/b", "a/b/file", "none", "none/below", "a/b/none", "a/b/file/below", "a/b/file/below/it"}) {
                assert(no_link_below(root, root / yes));
                assert(contained(root, root / yes));  // it never says yes where the real paths say no
            }
            assert(no_link_below(root, root));
            for (const char* asks : {"out", "out/secret", "a/leaf", "in/b/file", "out/none"}) assert(!no_link_below(root, root / asks));
        }
        assert(!contained(game, game / "out/secret") && contained(game, game / "in/b/file"));
        assert(!no_link_below(game, top / "gamer/a") && !no_link_below(game, top / "other") && !no_link_below("", top));
        assert(no_link_below("/", "/none"));
        assert(!no_link_below(game, game / "a/leaf/below"));  // below a link that leads to a file
        for (int again = 0; again < 2; ++again) {
            assert(encore::below_a_file(game / "a/b", "file/assets/bin") && encore::below_a_file(game / "a/b", "file/"));
            assert(!encore::below_a_file(game / "a/b", "file") && !encore::below_a_file(game, "a/b") && !encore::below_a_file(game, "none/b") && !encore::below_a_file(game, ""));
        }
        using V = std::vector<fs::path>; const V mounts{"/home/steamos/games", "", "/home/steamos/x"};
        for (const char* own : {"/storage/emulated/0/a", "/data", "/homes/a", "/hom"}) assert(encore::not_of_the_headset(own, mounts));
        for (const char* asks : {"/home/steamos/games/a", "/home", "/storage/../home/steamos", "//home/steamos/x", "/./home/steamos/x", "home/x", "/", ""})
            assert(!encore::not_of_the_headset(asks, mounts));
        assert(!encore::not_of_the_headset("/storage/a", V{"relative/folder"}));
    }""", flags=["-std=c++20", "-I" + str(ENCORE / "files/src")])
    subprocess.run([exe, str(tmp_path)], check=True, timeout=20)


def test_the_engine_asks_it_before_the_real_paths():
    patch = (ENCORE / "patches/55-paths-once.patch").read_text(encoding="utf-8")
    assert "+  if (encore::no_link_below(out->root, out->host)) return 0;" in patch
    assert "+      if (out->readonly && encore::below_a_file(c.obb_dir, " in patch and "return -err::enotdir;" in patch
    assert patch.index("not_of_the_headset(path,") < patch.index("lexically_normal()")
