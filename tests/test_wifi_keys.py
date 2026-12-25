"""How a Wi-Fi network is joined: with protected management frames required, or without any. device/holo-wifi.sh, run here.

The driver works without PMF whenever they are only "optional", while the access point has been told otherwise: the headset's packets then
wait 100 ms, three beacons in thirteen (measured 2026-12-25, docs/streaming.md, "Wi-Fi alone"). So NetworkManager's default is
"disable" and wpa_supplicant takes no SAE without PMF. A profile saved for WPA3 stays WPA3, whatever is in the air; one saved for WPA2 is
joined as WPA3 only while there is nothing else. The script runs against a fake wpa_cli and nmcli.
"""
import os
import re
import shutil
import subprocess
from pathlib import Path

import pytest

from conftest import ROOT

TEXT = (Path(ROOT) / "device" / "holo-wifi.sh").read_text(encoding="utf-8")

def commands():
    return [ln.strip() for ln in TEXT.splitlines() if ln.strip() and not ln.strip().startswith("#")]

def written(path):
    m = re.search(r"cat > " + re.escape(path) + r" <<'EOF2'\n(.*?)\nEOF2\n", TEXT, re.S)
    assert m
    return m.group(1) + "\n"

# usage: wpa_cli -p DIR -i IF [CMD [ARGS]]; without a command: the events of $T/events, as it prints them when it stays attached
WPA_CLI = r"""#!/bin/sh
case "$5" in
	'') cat "$T/events";;
	list_networks) printf 'network id / ssid / bssid / flags\n0\t%s\tany\t[CURRENT]\n' "$(cat "$T/ssid")";;
	scan_results) printf 'bssid / frequency / signal level / flags / ssid\n'; cat "$T/scan";;
	bss) echo "id=1"; cat "$T/ie";;
	*) echo "wpa $5 $6 $7" >> "$T/log";;
esac
"""
NMCLI = r"""#!/bin/sh
case "$*" in
	"-g GENERAL.CON-UUID device show wlan0") cat "$T/uuid";;
	"-g 802-11-wireless-security.key-mgmt connection show "*) cat "$T/keys";;
	"-g 802-11-wireless-security.pmf connection show "*) cat "$T/pmf";;
	"connection modify --temporary "*"wireless-security.pmf "*) echo "$6 (required)" > "$T/pmf"; echo "modify $4 pmf $6" >> "$T/log";;
	"connection modify --temporary "*) [ -e "$T/refuse" ] && exit 1; echo "$6" > "$T/keys"; echo "modify $4 $6" >> "$T/log";;
	"connection modify "*) echo "SAVED PROFILE WRITTEN" >> "$T/log";;
	*"connection up "*) [ -e "$T/scan2" ] && mv "$T/scan2" "$T/scan";;
esac
case "$*" in
	*"connection up "*) echo "up $5" >> "$T/log";;
esac
"""
NOT_FOUND = "<3>CTRL-EVENT-NETWORK-NOT-FOUND "
SCRIPT = written("/usr/local/sbin/q1-wifikeys")
RULE = "wpa set sae_check_mfp 1"
MIXED = "[WPA2-PSK+SAE+PSK-SHA256-CCMP][SAE-H2E][ESS]"
MIXED_FT = "[WPA2-PSK+SAE+FT/PSK+FT/SAE-CCMP][SAE-H2E][ESS]"
WPA3 = "[WPA2-SAE-CCMP][SAE-H2E][ESS]"
WPA2 = "[WPA2-PSK-CCMP][WPS][ESS]"

def rsn(caps, akms=(2,)):
    """An access point's elements as wpa_cli prints them: a name, rates, then the RSN element with these capabilities."""
    body = "0100" + "000fac04" + "0100" + "000fac04" + f"{len(akms):02x}00" + "".join(f"000fac{a:02x}" for a in akms) + f"{caps:02x}00"
    return "0004686f6d65" + "010830300c1218243048" + f"30{len(body) // 2:02x}" + body + "2d021a30"

def run(tmp_path, profile, *flags, ssid="home net", then=None, events=None, refuse=False, uuid="u-1", others=(), caps=0x0c):
    """What the script did, in order: ["wpa ...", "modify UUID KEYS", "up UUID"]."""
    if os.name == "nt" or not shutil.which("sh"):
        pytest.skip("no sh")
    scan = "".join(f"02:00:00:00:00:{i:02x}\t5785\t-40\t{f}\t{ssid}\n" for i, f in enumerate(flags))
    scan += "".join(f"02:00:00:00:01:{i:02x}\t2412\t-60\t{f}\t{s}\n" for i, (f, s) in enumerate(others))
    for name, body in (("scan", scan), ("ssid", ssid), ("uuid", uuid + "\n" if uuid else ""), ("keys", profile + "\n"),
                       ("pmf", "0 (default)\n"), ("ie", "ie=" + rsn(caps) + "\n"), ("events", "\n".join(events or []) + "\n"), ("log", "")):
        (tmp_path / name).write_text(body)
    if then:  # what is in the air once the network was joined anew
        (tmp_path / "scan2").write_text(f"02:00:00:00:00:{0:02x}\t5785\t-40\t{then}\t{ssid}\n")
    if refuse:
        (tmp_path / "refuse").write_text("")
    for name, body in (("wpa_cli", WPA_CLI), ("nmcli", NMCLI), ("sleep", "#!/bin/sh\n"), ("run", SCRIPT.replace("/run/q1-wifikeys.sae", "$T/ours"))):
        (tmp_path / name).write_text(body)
        (tmp_path / name).chmod(0o755)
    env = dict(os.environ, PATH=f"{tmp_path}:{os.environ['PATH']}", T=str(tmp_path))
    subprocess.run(["sh", str(tmp_path / "run"), *([] if events else ["once"])], env=env, capture_output=True, timeout=20)
    return (tmp_path / "log").read_text().splitlines()

def test_networkmanager_asks_for_no_pmf_by_default():
    assert written("/etc/NetworkManager/conf.d/20-quest1-pmf.conf") == "[connection]\nwifi-sec.pmf=1\n"  # 1: disable

def test_the_service_is_enabled():
    assert any(re.fullmatch(r"systemctl enable( \S+)* q1-wifikeys\.service( \S+)*", c) for c in commands())

@pytest.mark.parametrize("flags", [[MIXED], [MIXED_FT], [WPA3, WPA2], [WPA2], [WPA3]])
@pytest.mark.parametrize("event", ["<3>CTRL-EVENT-CONNECTED - x", "<3>CTRL-EVENT-NETWORK-NOT-FOUND "])
def test_a_wpa3_profile_is_never_joined_as_wpa2(tmp_path, flags, event):
    """An access point of the same name with WPA2 must not get a WPA2 handshake out of it."""
    assert run(tmp_path, "sae", *flags, events=[event] * 2) == [RULE]

@pytest.mark.parametrize("profile,flags", [
    ("sae", [WPA3]),
    ("wpa-psk", [WPA2]),
    ("wpa-psk", [MIXED]),
    ("sae", []),                                       # out of sight: nothing to go by
    ("wpa-psk", []),
    ("sae", ["[WPA2-PSK-SHA256-CCMP][ESS]"]),          # not plain WPA2
    ("wpa-eap", ["[WPA2-EAP-CCMP][ESS]"]),
])
def test_what_fits_is_left_alone(tmp_path, profile, flags):
    assert run(tmp_path, profile, *flags) == [RULE]

def test_wpa3_only_is_still_joined(tmp_path):
    """A router changed to WPA3 only, or a profile turned to WPA2 before that: no network fits, which wpa_supplicant says."""
    assert run(tmp_path, "wpa-psk", WPA3, events=["<3>CTRL-EVENT-NETWORK-NOT-FOUND "]) == [RULE, "modify u-1 sae", "up u-1"]

@pytest.mark.parametrize("last", [NOT_FOUND, "<3>CTRL-EVENT-CONNECTED - x"])
def test_a_router_that_goes_to_wpa3_only_and_back(tmp_path, last):
    """A WPA2 profile: WPA3 at the first search that finds nothing, once; WPA2 again as soon as that is offered."""
    log = run(tmp_path, "wpa-psk", WPA3, then=MIXED, events=[NOT_FOUND, last, last])
    assert log == [RULE, "modify u-1 sae", "up u-1", "modify u-1 wpa-psk", "up u-1"]

def test_a_second_look_changes_nothing(tmp_path):
    log = run(tmp_path, "wpa-psk", WPA3, events=[NOT_FOUND, "<3>CTRL-EVENT-CONNECTED - x", NOT_FOUND])
    assert log == [RULE, "modify u-1 sae", "up u-1"]

def test_what_was_done_for_one_network_does_not_count_for_another(tmp_path):
    (tmp_path / "ours").write_text("u-0\n")
    assert run(tmp_path, "sae", MIXED) == [RULE]

def test_another_network_does_not_count(tmp_path):
    assert run(tmp_path, "wpa-psk", WPA3, others=[(WPA2, "home"), (WPA2, "home net 2")]) == [RULE, "modify u-1 sae", "up u-1"]

def test_a_name_with_special_characters(tmp_path):
    assert run(tmp_path, "wpa-psk", WPA3, ssid="l'a & \\\\x \"b\" $c")[1:] == ["modify u-1 sae", "up u-1"]

def test_a_change_networkmanager_refuses_is_not_joined(tmp_path):
    assert run(tmp_path, "wpa-psk", WPA3, refuse=True) == [RULE]

def test_no_connection_no_change(tmp_path):
    assert run(tmp_path, "wpa-psk", WPA3, uuid="") == [RULE]

def test_the_rule_comes_back_with_wpa_supplicant_s_interface(tmp_path):
    log = run(tmp_path, "wpa-psk", WPA2, events=["Connection to wpa_supplicant re-established", "<3>CTRL-EVENT-CONNECTED - x"])
    assert log == [RULE, RULE]

def test_wpa2_that_requires_pmf_is_still_joined(tmp_path):
    """MFPR (0x40) in the access point's capabilities: with "disable" nothing fits, so this one profile requires them, once."""
    log = run(tmp_path, "wpa-psk", WPA2, caps=0xcc, events=[NOT_FOUND, NOT_FOUND])
    assert log == [RULE, "modify u-1 pmf 3", "up u-1"]

@pytest.mark.parametrize("caps", [0x0c, 0x8c])  # none; optional (MFPC, 0x80)
def test_a_network_missed_for_another_reason_gets_no_pmf(tmp_path, caps):
    assert run(tmp_path, "wpa-psk", WPA2, caps=caps, events=[NOT_FOUND]) == [RULE]

def test_pmf_is_not_required_of_a_network_that_was_joined(tmp_path):
    assert run(tmp_path, "wpa-psk", WPA2, caps=0xcc, events=["<3>CTRL-EVENT-CONNECTED - x"]) == [RULE]
