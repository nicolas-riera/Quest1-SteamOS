"""The game controllers' udev rule written by device/holo-bluetooth.sh (docs/bluetooth.md, "Game controllers'
permissions"): Steam (user steamos, group input) can open the pads' nodes, and only root the WMR and
PS VR2 Sense controllers' hidraw nodes, which q1wmrd reads."""
import fnmatch
import re
from pathlib import Path

SCRIPT = Path(__file__).resolve().parent.parent / "device" / "holo-bluetooth.sh"


def rules():
    text = SCRIPT.read_text(encoding="utf-8")
    m = re.search(r"cat > /etc/udev/rules\.d/99-quest1-gamepads\.rules <<'EOT'\n(.*?)\nEOT\n", text, re.S)
    assert m, "holo-bluetooth.sh no longer writes 99-quest1-gamepads.rules"
    return [l for l in m.group(1).splitlines() if l.strip() and not l.startswith("#")]


def parse(rule):
    keys, assign = {}, {}
    for k, op, v in re.findall(r'([A-Z_]+(?:\{[A-Z_]+\})?)(==|=)"([^"]*)"', rule):
        (keys if op == "==" else assign)[k] = v
    return keys, assign


def apply(device):
    """Group and mode udev gives a device (the last matching rule wins), as (group, mode)."""
    group, mode = "root", "0600"  # what systemd's uaccess rules leave without a seat session
    for rule in rules():
        keys, assign = parse(rule)
        ok = True
        for k, pattern in keys.items():
            if k == "KERNELS":
                ok &= any(fnmatch.fnmatchcase(p, alt) for p in device["parents"] for alt in pattern.split("|"))
            elif k.startswith("ENV{"):
                v = device["env"].get(k[4:-1], "")
                ok &= fnmatch.fnmatchcase(v, pattern) and v != ""
            else:
                ok &= fnmatch.fnmatchcase(device.get(k, ""), pattern)
        if ok:
            group, mode = assign.get("GROUP", group), assign.get("MODE", mode)
    return group, mode


def hidraw(vid, pid):
    return {"SUBSYSTEM": "hidraw", "env": {}, "parents": ["0005:%s:%s.0003" % (vid, pid), "hci0:256"]}


def test_pads_go_to_the_input_group():
    for vid, pid in [("054C", "0CE6"), ("057E", "2009"), ("28DE", "1205"), ("2DC8", "6012"), ("045E", "0B13")]:
        assert apply(hidraw(vid, pid)) == ("input", "0660"), vid
    joystick = {"SUBSYSTEM": "input", "env": {"ID_INPUT_JOYSTICK": "1"}, "parents": ["0005:054C:0CE6.0003"]}
    assert apply(joystick) == ("input", "0660")


def test_tracked_controllers_stay_root():
    for vid, pid in [("045E", "065B"), ("045E", "065D"), ("045E", "066A"), ("054C", "0E45"), ("054C", "0E46")]:
        assert apply(hidraw(vid, pid)) == ("root", "0600"), pid


def test_other_nodes_are_left_alone():
    assert apply(hidraw("046D", "C52B")) == ("root", "0600")
    keyboard = {"SUBSYSTEM": "input", "env": {"ID_INPUT_KEYBOARD": "1"}, "parents": ["0005:046D:C52B.0001"]}
    assert apply(keyboard) == ("root", "0600")
