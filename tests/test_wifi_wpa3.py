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


RECONNECT = (Path(ROOT) / "kernel/wifi-wpa3-reconnect.patch").read_text(encoding="utf-8")


def test_a_saved_key_that_the_access_point_refuses_is_dropped(build_native):
    """A tester's access point went away for 17 s, then refused every association with status 1: the driver skips WPA3's password exchange
    while it has a saved key, and dropped that key for one status only, "invalid PMKID" (2026-12-26). The patched lines, before and after."""
    assert '\n\tgit -C kernel apply "$P/kernel/wifi-wpa3-reconnect.patch"\n' in (Path(ROOT) / "tools/build-boot.sh").read_text(encoding="utf-8")
    hunk = RECONNECT.split("AP.\n \t */\n", 1)[1].splitlines()
    block = {sign: "\n".join(ln[1:] for ln in hunk if ln[:1] in " " + sign) + "\n}" for sign in "-+"}
    source = """#include <stdio.h>
#include <string.h>
#include <stdbool.h>
typedef unsigned int uint32_t; typedef unsigned char tSirMacAddr[6];
typedef struct { struct { tSirMacAddr bytes; } BSSID; char ssid_len; } tPmkidCacheInfo;
struct session { int sessionId; int saved; struct { tSirMacAddr bssId; } joinFailStatusCode; };
struct rsp { int statusCode; };
enum { eSIR_SME_SUCCESS, eSIR_SME_ASSOC_REFUSED = 40, TIMEOUT, eSIR_MAC_INVALID_PMKID = 53 };
#define qdf_mem_zero(p, n) memset(p, 0, n)
#define qdf_mem_copy memcpy
#define sme_warn(...) (void)0
static bool csr_lookup_pmkid_using_bssid(void *m, struct session *s, tPmkidCacheInfo *k, uint32_t *i) { *i = 0; return s->saved && k->BSSID.bytes[5] == 7; }
static void sme_roam_del_pmkid_from_cache(void *m, int id, tPmkidCacheInfo *k, bool all) { }
#define HEAD struct rsp r = { status }, *pSmeJoinRsp = &r; struct session s = { 0, saved, { { 1, 2, 3, 4, 5, 7 } } }, *session_ptr = &s; \\
	void *pMac = 0, *mac_handle = 0; tPmkidCacheInfo pmksa_entry; uint32_t pmkid_index; bool retry_same_bss = false; (void)pMac; (void)pmkid_index;
static int before(int status, uint32_t reason_code, int saved) { HEAD
%s
	return retry_same_bss; }
static int after(int status, uint32_t reason_code, int saved) { HEAD
%s
	return retry_same_bss; }
int main(void) {
	int c[][3] = { { eSIR_SME_ASSOC_REFUSED, 1, 1 }, { eSIR_SME_ASSOC_REFUSED, 1, 0 }, { eSIR_SME_ASSOC_REFUSED, 53, 1 }, { TIMEOUT, 1, 1 } };
	for (int i = 0; i < 4; i++) printf("%%d%%d ", before(c[i][0], c[i][1], c[i][2]), after(c[i][0], c[i][1], c[i][2]));
	return 0; }
""" % (block["-"], block["+"])
    out = subprocess.run([build_native(source, "c")], capture_output=True, text=True, check=True).stdout
    assert out.split() == ["01", "00", "11", "00"]  # refused with a saved key; without one; "invalid PMKID"; no answer


def test_the_access_point_is_told_what_the_handshake_repeats():
    """wpa_supplicant's RSN Extension element goes into the association request; the driver said "UNKNOWN IE: F4" and left it out."""
    assert re.search(r"^\+\t\tcase 244:$(\n\+.*)+wlan_hdd_add_assoc_ie\(adapter, genie - 2,\n\+\s+eLen \+ 2\);", RECONNECT, re.M)
