"""q1-wifiwatch: the line a minute on the Wi-Fi while a stream runs. device/holo-wifi.sh writes it, this test runs its words."""
import re
from pathlib import Path

from conftest import ROOT

TEXT = (Path(ROOT) / "device" / "holo-wifi.sh").read_text(encoding="utf-8")
CODE = re.search(r"cat > /usr/local/sbin/q1-wifiwatch <<'EOF2'\n(.*?)\nEOF2\n", TEXT, re.S)[1]
M = {"__name__": "q1wifiwatch"}
exec(compile(CODE, "q1-wifiwatch", "exec"), M)

MAC = ":".join(["02"] + ["00"] * 4 + ["01"])  # made up
STATION = "Station " + MAC + """ (on wlan0)
\trx packets:\t2760989
\ttx packets:\t207717
\ttx retries:\t1871
\tsignal:  \t-37 dBm
\tsignal avg:\t-40 [-40, -40] dBm
\ttx bitrate:\t%s
"""
GOOD = STATION % "866.7 MBit/s VHT-MCS 9 80MHz short GI VHT-NSS 2"
BAD = STATION % "360.0 MBit/s VHT-MCS 8 40MHz short GI VHT-NSS 2"
STATUS = "bssid=" + MAC + "\nssid=home net\nkey_mgmt=WPA2-PSK\nwpa_state=COMPLETED\naddress=" + MAC + "\n"

def test_a_good_link():
    words, sent, retries = M["link"](GOOD, STATUS)
    assert (words, sent, retries) == ("WPA2-PSK, pmf 0, 866.7 Mbit/s, 80 MHz, -37 dBm", 207717, 1871)
    text = M["line"](words, 5000, 3, [1.0] * 19 + [4.0], 20)
    assert "HELD" not in text and text.endswith("20 of 20, median 1 ms, worst 4, 0 over 50 ms")

def test_a_link_that_waits_for_the_beacon():
    words, _, _ = M["link"](BAD, STATUS + "pmf=1\n")
    assert "pmf 1, 360.0 Mbit/s, 40 MHz" in words
    assert "HELD" in M["line"](words, 400, 150, [70.0] * 20, 20)
    assert "HELD" in M["line"](words, 400, 150, [], 20)  # no answer at all

def test_no_name_nor_address():
    text = M["line"](*M["link"](GOOD, STATUS), [1.0], 20)
    assert "home net" not in text and "02:00" not in text

def test_a_link_that_says_nothing():
    assert M["link"]("", "")[1:] == (0, 0)
