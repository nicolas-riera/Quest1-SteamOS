"""src/q1desktop/q1apps.cpp: the icon an app gives its window, and the windows that are left."""
import subprocess
from pathlib import Path

CPP = r"""
#include <cstdint>
#include <cstdio>
#include <vector>
// (a long of the headset has 64 bits, one of Windows has 32)
typedef uint64_t ulong64;
@CODE@
using V = std::vector<ulong64>;
static int fails;
static void is(const char *what, const V &v, ulong64 want)
{
	const ulong64 got = best_icon(v.data(), v.size());
	if (got != want)
		fails++, printf("%s: %d, not %d\n", what, (int)got, (int)want);
}
static void add(V &v, ulong64 w, ulong64 h) { v.push_back(w), v.push_back(h), v.insert(v.end(), w * h, 0); }
int main()
{
	V v;
	is("nothing", v, 0);
	add(v, 16, 16);
	add(v, 64, 64);
	add(v, 32, 32);
	add(v, 300, 300);
	is("the largest up to 256", v, 2 + 256);
	const size_t all = v.size();
	v.push_back(8);
	is("cut after a width", v, 2 + 256);
	v.push_back(8);
	is("cut before its pixels", v, 2 + 256);
	v.resize(all);
	// as Xlib gives 0xffffffff and 0x80000000 on 64 bits
	for (ulong64 h : {~0ull, ~0ull << 31, 1ull << 63, ~0ull / 2})
		for (ulong64 w : {2ull, 4ull, ~0ull}) {
			V bad = v;
			bad.push_back(w), bad.push_back(h);
			is("sizes that are none", bad, 2 + 256);
			is("alone", {w, h}, 2);
		}
	return fails;
}
"""


def test_the_icon_of_an_app(root, build_native):
    s = (Path(root) / "src/q1desktop/q1apps.cpp").read_text(encoding="utf-8")
    code = s[s.index("static unsigned long best_icon("):s.index("// _NET_WM_ICON (32-bit ARGB")]
    r = subprocess.run([build_native(CPP.replace("@CODE@", code.replace("unsigned long", "ulong64")))], capture_output=True, text=True, timeout=20)
    assert r.returncode == 0, r.stdout


def test_a_window_that_is_left_gives_back_what_the_x_server_holds(root):
    s = (Path(root) / "src/q1desktop/q1apps.cpp").read_text(encoding="utf-8")
    before = s.split("wins.erase(it)")[:-1]
    assert before and all("win_free(" in b[-120:] for b in before)
