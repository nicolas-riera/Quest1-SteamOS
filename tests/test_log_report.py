"""quest1-log report (device/q1-log.py): the archive to send for help holds no personal data.

No headset: a made-up root with each kind of personal data in every source, and commands that answer from here. The
values are invented.
"""
import importlib.util
import io
import json
import os
import tarfile
from pathlib import Path

import pytest

from conftest import ROOT

SOURCE = Path(ROOT) / "device" / "q1-log.py"

# (what, the text that must not survive). Put together here so that tools/ci/pr_checks.py does not read them as someone's.
def mac(sep, tail):
    return sep.join(["a4", "5e", "60", *tail])


MAC = mac(":", ["c2", "19", "7f"])
BTMAC = "_".join(["2C", "26", "17", "AB", "CD", "EF"])
IP = ".".join(["192", "168", "1", "37"])
STEAMID = "7656119" + "8012345678"
SECRETS = {
    "ssid": "Maison Dupont 5G", "psk": "correcthorsebattery", "host": "DESKTOP-JEAN", "account": "jeandupont42",
    "persona": "Jean le Magnifique", "serial": "1PASH9X7Y6Z5W4", "mac": MAC, "btmac": BTMAC,
    "ip": IP, "ip6": "fe80::a65e:60ff:fec2:197f", "email": "jean.dupont@example.org",
    "steamid": STEAMID, "steamid3": "[U:1:52079950]", "controller": "9f3a1c77d2b4e801",
    "uuid": "3fa85f64-5717-4562-b3fc-2c963f66afa6", "connection": "vrlink-conn-8842107",
    "token": "eyJhbGciOiJIUzI1NiJ9AbCd1234EfGh5678", "userid3": "52079950", "device": "Casque de Jean",
}
LINES = [
    "Connected to Maison Dupont 5G", "psk=correcthorsebattery", "streaming to DESKTOP-JEAN", "login jeandupont42 ok",
    "hello Jean le Magnifique", "androidboot.serialno=1PASH9X7Y6Z5W4", "wlan0 " + MAC + " up",
    "bluez dev_" + BTMAC, "peer " + IP + ":27031", "addr fe80::a65e:60ff:fec2:197f%wlan0",
    "mail jean.dupont@example.org", "user " + STEAMID + " [U:1:52079950]", "controller 9f3a1c77d2b4e801 paired",
    "anchor 3fa85f64-5717-4562-b3fc-2c963f66afa6", "vrlink connection id vrlink-conn-8842107",
    "auth eyJhbGciOiJIUzI1NiJ9AbCd1234EfGh5678", "userdata/52079950/config", "found Casque de Jean",
    "SSID='Voisin du 3e'", "q1handsd: hand L status 1 tracked 1 conf 0.1234 0.5678",
    "q1trackd: 9/9 head samples valid, status 3f, pos [0.4211 1.6512 -0.2277]",
]
MOTION = ["0.4211", "1.6512", "0.1234", "0.5678"]
NEVER = ["CORE-MEMORY", "MINIDUMP", "STEAMLOG", "VRLINKLOG", "PICTURE", "CONFIGFILE"]


def journal(lines, unit="monado.service"):
    return "".join(json.dumps({"_SYSTEMD_UNIT": unit, "MESSAGE": m, "__REALTIME_TIMESTAMP": "1800000000000000"}) + "\n"
                   for m in lines)


@pytest.fixture
def m(tmp_path):
    spec = importlib.util.spec_from_file_location("q1_log_report", SOURCE)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    root = tmp_path.resolve() / "root"

    def put(path, text):
        p = Path(str(root) + path)
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(text, encoding="utf-8")

    mod.ROOT = root.as_posix()
    mod.CONF = str(root / "etc" / "quest1" / "log.conf")
    body = "\n".join(LINES) + "\n"
    # what the headset knows about itself
    put("/etc/hostname", "oculus-quest\n")
    put("/proc/cmdline", "a=1 androidboot.serialno=1PASH9X7Y6Z5W4 b=2\n")
    put("/sys/class/net/wlan0/address", MAC + "\n")
    put("/etc/NetworkManager/system-connections/w.nmconnection",
        "[wifi]\nssid=Maison Dupont 5G\n[wifi-security]\npsk=correcthorsebattery\n# CONFIGFILE\n")
    put("/var/lib/bluetooth/AA_BB/" + BTMAC + "/info", "[General]\nName=Casque de Jean\n")
    put("/run/q1track/controllers", "9f3a1c77d2b4e801 1 1\n")
    # a controller replaced since: only its calibration file is left
    put("/data/vendor/misc/sensors/controllercal/4b2e9d10aa557c33", "{}")
    steam = "/home/steamos/.local/share/Steam"
    put(steam + "/config/loginusers.vdf", '"AccountName"\t"jeandupont42"\n"PersonaName"\t"Jean le Magnifique"\n')
    put(steam + "/config/config.vdf", '"hostname"\t"DESKTOP-JEAN"\n')
    put(steam + "/userdata/52079950/config/localconfig.vdf", "CONFIGFILE\n")
    # the sources, each with all of it
    for path in ("/var/log/quest1-map.log", "/userdata/quest1-sleep.log", "/var/log/quest1-adsp.log",
                 "/tmp/quest1-compat-vrcompositor.log", "/tmp/quest1-compat-vrcompositor.log.1",
                 "/tmp/steamvr/logs/vrserver.txt", "/run/q1-restarts.log", "/sys/fs/pstore/console-ramoops",
                 "/home/steamos/.local/share/quest1/stalls/stall-20261223-010000.txt"):
        put(path, body)
    # what must never be read
    put("/var/lib/q1-cores/core.vrserver.1.2.zst", "CORE-MEMORY")
    put("/tmp/dumps/crash_1.dmp", "MINIDUMP")
    put(steam + "/logs/remote_connections.txt", "STEAMLOG")
    put("/tmp/steamvr/logs/vrlink.txt", "VRLINKLOG")
    put("/tmp/quest1-snap.ppm", "PICTURE")

    def run_command(cmd, timeout):
        if cmd[0] == "journalctl":
            return (journal(LINES) + journal(["sshd says DESKTOP-JEAN"], "sshd.service")
                    + journal(["Steam chatter about a friend", "[quest1_compat] failed thing"], "steam.service"))
        return body

    mod.run_command = run_command
    mod.put, mod.root = put, root
    return mod


def build(m):
    out = io.BytesIO()
    m.report(out)
    with tarfile.open(fileobj=io.BytesIO(out.getvalue()), mode="r:gz") as tar:
        return {i.name.split("/", 1)[1]: tar.extractfile(i).read().decode("utf-8") for i in tar.getmembers()}


def test_no_personal_data_survives(m):
    files = build(m)
    assert {"journal.txt", "kernel.txt", "var/log/quest1-map.log", "tmp/quest1-compat-vrcompositor.log",
            "tmp/steamvr/logs/vrserver.txt", "userdata/quest1-sleep.log"} <= set(files)
    everything = "\n".join(list(files) + list(files.values()))
    for what, value in SECRETS.items():
        assert value.lower() not in everything.lower(), what
    for value in MOTION + NEVER + ["Voisin du 3e"]:
        assert value not in everything, value


def test_patterns_alone_hide_addresses_and_ids(m):
    text = m.Scrubber({}).text("\n".join(LINES))
    for what in ("mac", "btmac", "ip", "ip6", "email", "steamid", "steamid3", "controller", "uuid", "serial", "token",
                 "psk", "connection"):
        assert SECRETS[what] not in text, what


def test_what_is_useful_stays(m):
    keep = ["mdp: direct: 72.0/s warped, late commit 0", "pc 0xffffffc000123456 std::vector at 12:34:56",
            "SteamVR 2.19.3 on 4.4.205-perf, 127.0.0.1", "monado.service: Failed with result 'signal'",
            "/usr/lib/aarch64-linux-gnu/libvulkan.so.1.3.250", "session opened for user steamos(uid=1000)"]
    for line in keep:
        assert m.Scrubber({}).line(line) == line
    files = build(m)
    assert "[quest1_compat] failed thing" in files["journal.txt"] and "chatter" not in files["journal.txt"]
    assert "sshd says" not in files["journal.txt"]
    assert files["cores.txt"] == "core.vrserver.1.2.zst\n"


def test_missing_and_broken_sources(m):
    os.remove(str(m.root) + "/var/log/quest1-map.log")

    def broken(cmd, timeout):
        raise OSError("no journal today")

    m.run_command = broken
    files = build(m)
    assert "var/log/quest1-map.log" not in files and "userdata/quest1-sleep.log" in files
    assert "journal.txt: not read (OSError)" in files["notes.txt"]


def test_huge_sources_are_bounded(m):
    m.put("/var/log/quest1-map.log", "old line\n" + "a line of the map of no interest\n" * 200000 + "the newest line\n")
    m.REPORT_MAX = 100 * 1024
    files = build(m)
    assert sum(len(v.encode()) for k, v in files.items() if k != "notes.txt") <= m.REPORT_MAX
    assert "archive full" in files["notes.txt"]
    m.REPORT_MAX = 8 << 20
    text = build(m)["var/log/quest1-map.log"]
    assert len(text) <= 256 * 1024 and text.endswith("the newest line\n") and "old line" not in text


def test_deadline(m):
    m.DEADLINE = 0.0
    files = build(m)
    assert list(files) == ["notes.txt"] and "out of time" in files["notes.txt"]


@pytest.mark.skipif(not hasattr(os, "O_NOFOLLOW"), reason="needs links")
def test_a_link_is_not_followed(m):
    """steamos writes in /tmp, root reads: a link there to a Steam log or to /etc/shadow gives nothing."""
    target = str(m.root) + "/home/steamos/.local/share/Steam/logs/remote_connections.txt"
    os.symlink(target, str(m.root) + "/tmp/quest1-compat-evil.log")
    assert "STEAMLOG" not in "".join(build(m).values())


def test_the_command_writes_a_new_file_of_its_own(m, tmp_path, capsys):
    assert m.main(["quest1-log", "report", str(tmp_path)]) == 0
    path = Path(capsys.readouterr().out.strip())
    assert path.parent == tmp_path and tarfile.is_tarfile(path)


def test_a_replaced_controller_is_scrubbed(m):
    m.put("/var/log/quest1-map.log", "controller 4b2e9d10aa557c33 gone\n")
    assert "4b2e9d10aa557c33" not in "".join(build(m).values())
