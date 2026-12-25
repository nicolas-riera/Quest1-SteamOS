"""WPA3 Wi-Fi (issue #178): kernel/wifi-wpa3-version.patch, what cfg80211 does with the WPA version it is asked for.

wpa_supplicant 2.11 asks for WPA3 as "WPA version 3" (bit 2) on a kernel whose highest nl80211 attribute is 277 or above, as Meta's is
by one lone attribute; Meta's 4.4 knows the bits of versions 1 and 2 only, and refused every WPA3 connection before the
driver saw it. The driver wants WPA3 as version 2 with the SAE key management.
"""
import re
import subprocess
from pathlib import Path

from conftest import ROOT

PATCH = (Path(ROOT) / "kernel/wifi-wpa3-version.patch").read_text(encoding="utf-8")


def test_the_kernel_build_applies_it():
    build = (Path(ROOT) / "tools/build-boot.sh").read_text(encoding="utf-8")
    assert '\n\tgit -C kernel apply "$P/kernel/wifi-wpa3-version.patch"\n' in build


def test_version_3_reaches_the_driver_as_version_2(build_native):
    """The patched lines themselves, before and after the patch, with cfg80211's own check behind them."""
    hunk = PATCH.split("+++ b/net/wireless/nl80211.c\n", 1)[1].split("\n", 1)[1]
    after = "\n".join(ln[1:] for ln in hunk.splitlines() if ln[:1] in " +")
    before = "\n".join(ln[1:] for ln in hunk.splitlines() if ln[:1] in " -")
    bit = re.search(r"^\+\tNL80211_WPA_VERSION_3 = (1 << 2),$", PATCH, re.M)[1]
    source = """#include <stdio.h>
#include <errno.h>
#include <stdbool.h>
typedef unsigned int u32;
enum { NL80211_WPA_VERSION_1 = 1 << 0, NL80211_WPA_VERSION_2 = 1 << 1, NL80211_WPA_VERSION_3 = %s };
enum { NL80211_ATTR_WPA_VERSIONS, N };
struct genl_info { u32 *attrs[N]; };
struct settings { u32 wpa_versions; };
static u32 nla_get_u32(u32 *a) { return *a; }
static bool nl80211_valid_wpa_versions(u32 v) { return !(v & ~(NL80211_WPA_VERSION_1 | NL80211_WPA_VERSION_2)); }
static int before(struct genl_info *info, struct settings *settings) {
%s
	return 0; }
static int after(struct genl_info *info, struct settings *settings) {
%s
	return 0; }
int main(void) {
	for (u32 v = 0; v < 16; v++) {
		struct genl_info info = { { &v } };
		struct settings a = { 0 }, b = { 0 };
		int ra = before(&info, &a), rb = after(&info, &b);
		printf("%%u %%d %%d %%u\\n", v, ra ? -1 : (int)a.wpa_versions, rb ? -1 : (int)b.wpa_versions, b.wpa_versions);
	}
	return 0; }
""" % (bit, before, after)
    out = subprocess.run([build_native(source, "c")], capture_output=True, text=True, check=True).stdout
    got = {int(v): (int(a), int(b)) for v, a, b, _ in (ln.split() for ln in out.splitlines())}
    assert got[4] == (-1, 2) and got[5] == (-1, 3)  # WPA3; WPA3 beside WPA1: refused before, version 2 now
    assert all(got[v] == (v, v) for v in range(4))  # what worked is left alone
    assert all(got[v] == (-1, -1) for v in range(8, 16))  # a version nobody knows is still refused
