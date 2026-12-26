"""quest1-standby (device/holo-frame-mode.sh): the sleep, with simulated time, wakeups, USB and battery.

No headset: the script is taken out of the heredoc that installs it, and its sysfs, radio and systemd calls are
replaced. What only the headset can check is listed in docs/sleep.md ("Not tested").
"""
import os
import subprocess
import sys
import threading
import time
from pathlib import Path
from unittest.mock import Mock, patch

from conftest import ROOT

SOURCE = Path(ROOT) / "device" / "holo-frame-mode.sh"


def helper(area, name):
    source = SOURCE.read_text(encoding="utf-8")
    return source.split(f"cat > /usr/local/sbin/{name} <<", 1)[1].split("\n", 1)[1].split("\nEOF", 1)[0]


def load():
    """The script's namespace. It imports fcntl, which Windows lacks: a stub there (the tests replace its lock)."""
    ns = {"__name__": "test"}
    stub = {} if sys.platform != "win32" else {"fcntl": Mock()}
    with patch.dict(sys.modules, stub):
        exec(helper("frame-mode", "quest1-standby"), ns)
    return ns


def linux_calls():
    """O_NONBLOCK is Linux's (and macOS's): Windows lacks it."""
    return patch.object(os, "O_NONBLOCK", 0, create=True)


class World:
    """Simulated time (boottime, seconds), the events that wake the headset, the USB port and the battery.

    events: (time, kind) with kind "button", "prox" or an irq name (a wakeup that is neither); held: until when a PC
    holds the USB port awake; battery: a function of the time giving (percent, charging)."""

    def __init__(self, events, held_until=0.0, battery=lambda t: (80, False), stack="stopped", prox=True):
        self.t = 0.0
        self.events = sorted(events)
        self.held_until = held_until
        self.batt = battery
        self.alarm_at = None
        self.pending = None
        self.suspends = 0
        self.poweroff_at = None
        self.ns = ns = load()
        self.m = {n: Mock() for n in ("fan_standby", "record", "spawn_wake", "tracking", "bt_restore", "wifi_off",
                                      "wifi_on", "wowlan", "thaw_user", "clear_alarm")}
        self.m["bt_block"] = Mock(return_value=["hci0"])
        self.m["wifi_connected_standby"] = Mock(return_value=True)
        self.m["freeze_apps"] = Mock(return_value=5)
        self.m["prox_open"] = Mock(return_value=Mock(fd=99) if prox else None)
        ns.update(devices=lambda: ["button"],
                  boottime=lambda: self.t, held_wakeup_sources=lambda: ["a800000.ssusb"] if self.t < held_until else [],
                  irq_name=lambda irq: irq, suspend=self.suspend, set_alarm=self.set_alarm,
                  alarm_due=lambda a: self.alarm_at is not None and self.t >= self.alarm_at,
                  run_stack=lambda v: stack if v == "sleep" else "ok", lock_wait=lambda *a: (Mock(), False),
                  battery=self.battery, wait_wake=self.wait_wake, wake_on_put_on=lambda: prox, **self.m)

    def battery(self):
        cap, charging = self.batt(self.t)
        return {"cap": cap, "uah": -1, "charging": charging}

    def set_alarm(self, seconds):
        self.alarm_at = self.t + seconds
        return self.alarm_at

    def suspend(self):
        self.suspends += 1
        nxt = self.events[0] if self.events else (1e9, "never")
        if self.alarm_at is not None and self.alarm_at <= nxt[0]:
            self.t = max(self.t, self.alarm_at)
            return True, "rtc"
        self.events.pop(0)
        self.t = max(self.t, nxt[0])
        self.pending = nxt[1]
        return True, {"button": "pm8998_pon", "prox": "syncboss_wakeup"}.get(nxt[1], nxt[1])

    def wait_wake(self, fds, t0, prox, timeout):
        if self.pending in ("button", "prox"):
            kind, self.pending = self.pending, None
            return kind if kind == "button" or prox else None
        self.pending = None
        end = self.t + (timeout if timeout is not None else 1e9)
        while self.events and self.events[0][0] <= end:
            when, kind = self.events.pop(0)
            if kind == "button" or (kind == "prox" and prox):
                self.t = max(self.t, when)
                return kind
        self.t = end
        return None

    def run(self, tmp_path, setting="", env=None):
        (tmp_path / "setting").write_text(setting)
        self.ns.update(FLAG=str(tmp_path / "flag"), SETTING=str(tmp_path / "setting"), RADIOS=str(tmp_path / "radios"))
        with patch.object(os, "open", return_value=1), patch.object(subprocess, "run") as run, \
                patch.object(time, "sleep") as sleep, patch.dict(os.environ, env or {}), linux_calls():
            assert self.ns["main"]() == 0
        self.sleeps = sleep.call_args_list
        off = [c for c in run.call_args_list if c.args[0][:1] == ["systemctl"] and "poweroff.target" in c.args[0]]
        self.powered_off = bool(off)
        assert not (tmp_path / "flag").exists()
        return self.m["record"].call_args.args[0]


def test_standby(tmp_path):
    ns = load()
    ns.update(FLAG=str(tmp_path / "flag"), devices=lambda: [], tracking=Mock(), boottime=lambda: 0.0)
    assert ns["main"]() == 1
    ns["tracking"].assert_not_called()
    # a press while the panels go off: awake at once, nothing stopped
    ns.update(devices=lambda: ["button"], wait_wake=lambda *a: "button", battery=lambda: {"cap": 50, "uah": -1,
              "charging": False}, record=Mock(), fan_standby=Mock(), clear_alarm=Mock(), spawn_wake=Mock())
    with patch.object(os, "open", return_value=1), linux_calls():
        assert ns["main"]() == 0
    assert [c.args[0] for c in ns["tracking"].call_args_list] == ["SIGUSR2", "SIGUSR1"]
    ns["spawn_wake"].assert_not_called()
    assert not (tmp_path / "flag").exists()


def test_sleep_by_default(tmp_path):
    """No setting: the kernel suspend; a spurious wakeup, then the button; everything back as it was."""
    w = World([(10, "smp2p"), (100, "button")])
    line = w.run(tmp_path)
    assert w.suspends == 2
    assert "button 1 prox 0 rtc 0 other 1" in line and "stack stopped" in line and "deep=True" in line, line
    w.m["spawn_wake"].assert_called_once_with("audio", True)
    w.m["bt_restore"].assert_called_once_with(["hci0"])
    w.m["thaw_user"].assert_called_once()
    w.m["wifi_off"].assert_not_called() # 100 s: still the connected stage
    assert [c.args[0] for c in w.m["wowlan"].call_args_list] == [False]
    assert [c.args[0] for c in w.m["fan_standby"].call_args_list] == [True, False]
    assert not w.powered_off


def test_wifi_off_after_its_connected_stage(tmp_path):
    w = World([(2000, "button")])
    line = w.run(tmp_path)
    w.m["wifi_off"].assert_called_once()
    w.m["wifi_on"].assert_called_once() # it was on before the sleep
    assert "rtc 2" in line, line # the Wi-Fi's stage at 600 s, the battery check at 1800 s
    # wifi=0: connected all along
    w = World([(2000, "button")])
    w.run(tmp_path, "wifi=0\n")
    w.m["wifi_off"].assert_not_called()


def test_power_off_at_the_floor(tmp_path):
    w = World([(5000, "button")], battery=lambda t: (80, False) if t < 1000 else (4, False))
    line = w.run(tmp_path)
    assert w.powered_off and "POWER OFF" in line
    w.m["spawn_wake"].assert_not_called()
    w.m["bt_restore"].assert_not_called() # powering off: the next boot gives the radios back (test_radios_back)
    assert (tmp_path / "radios").read_text().split() == ["hci0", "wifi"]


def test_radios_back(tmp_path):
    """The boot after a sleep that ended in a power-off turns Wi-Fi and Bluetooth on again: both stay off over a reboot
    (user, 2026-12-19). systemd-rfkill puts its saved "off" on the adapter when it appears, after a first unblock."""
    w = World([(5000, "button")])
    w.run(tmp_path)
    assert not (tmp_path / "radios").exists() # a wake gave them back
    ns = load()
    note = tmp_path / "radios"
    note.write_text("hci0 wifi\n")
    rf = tmp_path / "rfkill0"
    t = [0.0]

    def sleep(s):
        t[0] += s
        if t[0] == 5:
            rf.mkdir()
            (rf / "name").write_text("hci0")
            (rf / "soft").write_text("0")
        if t[0] == 7:
            (rf / "soft").write_text("1") # systemd-rfkill, late
    ns.update(RADIOS=str(note), FLAG=str(tmp_path / "flag"), wifi_on=Mock(), boottime=lambda: t[0])
    with patch.object(ns["glob"], "glob", side_effect=lambda p: [str(rf)] if rf.exists() else []), \
            patch.object(time, "sleep", sleep):
        assert ns["radios_back"]() == 0
        ns["wifi_on"].assert_called_once()
        assert (rf / "soft").read_text() == "0" and not note.exists() and t[0] < 20
        note.write_text("wifi\n") # Bluetooth was off before that sleep: left alone
        (rf / "soft").write_text("1")
        ns["radios_back"]()
        assert (rf / "soft").read_text() == "1" and not note.exists()


def test_log_names_what_kept_it_awake(tmp_path):
    """The journal is in RAM: the sleep log on disk says what held the system awake (11 h awake, 2026-12-19)."""
    w = World([(5000, "button")], held_until=1e9)
    line = w.run(tmp_path)
    assert w.suspends == 0 and "kept awake by {'a800000.ssusb': " in line, line
    assert "kept awake" not in World([(5000, "button")]).run(tmp_path)


def test_lowbat_100_unplug_after_sleep_starts(tmp_path):
    """#103: starting on charge avoids the grace period even with lowbat=100."""
    w = World([(700, "button")], held_until=30, battery=lambda t: (80, t < 30))
    line = w.run(tmp_path, "lowbat=100\n")
    assert w.powered_off and w.t == w.ns["SETTLE"] + 300, line
    w.m["spawn_wake"].assert_not_called()

    # Unplugging before sleep instead makes the same 80 % a low start.
    w = World([(700, "button")], battery=lambda t: (80, False))
    line = w.run(tmp_path, "lowbat=100\n")
    assert w.powered_off and w.t == w.ns["SETTLE"] + 600, line


def test_sleep_at_exactly_five_percent(tmp_path):
    """#103: 5 % gets the full grace period unless a check sees 2 % or less."""
    w = World([(700, "button")], battery=lambda t: (5, False))
    line = w.run(tmp_path)
    assert w.powered_off and w.t == w.ns["SETTLE"] + 600, line

    # First check at 3 % must continue sleeping, second at 2 % must shut down.
    w = World([(700, "button")], battery=lambda t: (5 if t < 60 else 3 if t < 180 else 2, False))
    line = w.run(tmp_path)
    assert w.powered_off and w.t == w.ns["SETTLE"] + 240, line


def test_put_to_sleep_at_the_floor(tmp_path):
    """At 4 % (floor 5): not powered off at once, at 2 % or after 10 min asleep (user, 2026-12-16)."""
    w = World([(5000, "button")], battery=lambda t: (4, False) if t < 300 else (2, False))
    w.run(tmp_path)
    assert w.powered_off and 300 <= w.t < 600, w.t
    w = World([(5000, "button")], battery=lambda t: (4, False))
    w.run(tmp_path)
    assert w.powered_off and 600 <= w.t < 800, w.t
    w = World([(500, "button")], battery=lambda t: (4, False))
    w.run(tmp_path)
    assert not w.powered_off # woken within the 10 min


def test_charging_shows_the_charge(tmp_path):
    """While charging: a check every 5 min, awake long enough for q1-led to paint the colour; never powered off."""
    w = World([(1000, "button")], battery=lambda t: (3, True))
    line = w.run(tmp_path)
    assert not w.powered_off
    assert "rtc 4" in line, line # 300, 600 (and the Wi-Fi's stage), 900
    assert len([c for c in w.sleeps if c.args[0] == w.ns["CHARGING_SHOW"]]) == 3


def test_usb_awake_standby_then_unplugged(tmp_path):
    """A PC on the USB port: the awake standby; unplugged during the sleep, the suspend."""
    w = World([(500, "button")], held_until=300)
    line = w.run(tmp_path)
    assert w.suspends == 1 and w.t == 500
    assert "button 1" in line, line
    # plugged all along: never suspended, the button wakes it from the awake standby
    w = World([(500, "button")], held_until=1e9)
    w.run(tmp_path)
    assert w.suspends == 0
    w.m["thaw_user"].assert_called_once() # the apps were frozen in the awake standby too


def test_wake_by_putting_it_on(tmp_path):
    w = World([(50, "prox")])
    line = w.run(tmp_path)
    assert "prox 1" in line, line
    w.m["spawn_wake"].assert_called_once_with("audio", True)
    # the setting off: no handle on the sensor, the button only
    w = World([(50, "prox"), (80, "button")], prox=False)
    line = w.run(tmp_path)
    w.m["prox_open"].assert_not_called()
    assert "button 1 prox 0" in line, line


def test_monado_reading_syncboss_never_suspends(tmp_path):
    w = World([], stack="none")
    line = w.run(tmp_path, env={"QUEST1_STANDBY_MAX": "200"})
    assert w.suspends == 0 and "stack stopped" not in line


def test_awake_setting(tmp_path):
    w = World([(100, "button")])
    w.run(tmp_path, "awake\n")
    assert w.suspends == 0
    w.m["freeze_apps"].assert_called_once()


def test_battery_low():
    ns = load()
    cfg = {"lowbat": 5}
    for cap, charging, low_start, asleep, off in ((5, False, False, 0, True), (6, False, False, 0, False),
                                                  (3, True, False, 0, False), (3, False, True, 100, False),
                                                  (2, False, True, 100, True), (4, False, True, 600, True)):
        ns["battery"] = lambda: {"cap": cap, "uah": -1, "charging": charging}
        with patch.object(subprocess, "run") as run:
            assert ns["battery_low"](cfg, low_start, asleep) == off, (cap, charging, low_start, asleep)
        assert bool(run.call_args_list) == off


def test_settings(tmp_path):
    ns = load()
    ns["SETTING"] = str(tmp_path / "s")
    (tmp_path / "s").write_text("")
    assert ns["settings"]() == {"deep": True, "check": 1800, "lowbat": 5, "stack": "stop", "wifi": 600}
    (tmp_path / "s").write_text("deep\n") # what older versions wrote
    assert ns["settings"]()["deep"] is True
    (tmp_path / "s").write_text("awake check=0 lowbat=x stack=keep wifi=0 junk\n")
    assert ns["settings"]() == {"deep": False, "check": 0, "lowbat": 5, "stack": "keep", "wifi": 0}


def test_prox_reads_put_on():
    """Only a put-on after the state told at open wakes: worn when put to sleep, once taken off and put back on."""
    ns = load()
    msg = lambda v: ns["SB_MSG"].pack(1, ns["SB_MSG"].size, 1, ns["SB_POWERSTATE"], v)
    reads = [msg(ns["SB_PROX_ON"]), b"", msg(ns["SB_PROX_ON"]), b"", msg(ns["SB_PROX_OFF"]) + msg(ns["SB_PROX_ON"]), b""]
    with patch.object(os, "read", side_effect=lambda fd, n: reads.pop(0)), patch.object(time, "sleep"):
        p = ns["Prox"](7)
        assert p.covered is True # worn when it was put to sleep
        assert not p.read()      # still worn: no wake
        assert p.read()          # taken off and put back on
    reads = [b"", msg(ns["SB_PROX_ON"]), b""]
    with patch.object(os, "read", side_effect=lambda fd, n: reads.pop(0)), patch.object(time, "sleep"):
        p = ns["Prox"](7)
        assert p.covered is False # nothing told: not worn
        assert p.read()


def test_prox_asks_the_mcu_after_its_wakeup():
    """A put-on while the MCU sleeps comes as SYSTEM_UP alone (the Quest 1 has no wake reasons): a stream handle for a
    moment makes the MCU tell the state, and only a covered sensor wakes (2026-12-16, the first put-on test)."""
    ns = load()
    msg = lambda v: ns["SB_MSG"].pack(1, ns["SB_MSG"].size, 1, ns["SB_POWERSTATE"], v)
    for told, woke in ((ns["SB_PROX_ON"], True), (ns["SB_PROX_OFF"], False), (None, False)):
        reads = [b"", msg(ns["SB_SYSTEM_UP"]), b""] + ([msg(told), b""] if told is not None else [])
        clock = iter(range(1000))
        with patch.object(os, "read", side_effect=lambda fd, n: reads.pop(0) if reads else b""), \
                patch.object(time, "sleep"), patch.object(os, "open", return_value=42) as op, \
                patch.object(os, "close") as close, linux_calls():
            ns["boottime"] = lambda: next(clock) * 0.1
            ns["select"] = Mock(select=lambda r, w, x, t: (r, [], []))
            p = ns["Prox"](7)
            assert p.read() is woke, told
            assert op.call_args.args[0] == ns["SB_STREAM"]
            if not woke:
                close.assert_called_once_with(42)  # the stream stops again
                continue
            # put on: streaming until Monado has its own handle, so that it is told PROX_ON, not SYSTEM_DOWN (the
            # panels lit 1.7 s after the put-on, 2026-12-16)
            close.assert_not_called()
            has = iter([False, False, True])
            ns["monado_has_prox"] = lambda: next(has)
            p.close()
            assert [c.args[0] for c in close.call_args_list] == [42, 7]
            assert next(has, "done") == "done"  # it waited for Monado


def test_frozen_apps_only(tmp_path):
    """The apps by their systemd cgroup: never Meta's services that share uid 1000, nor the power button's daemon."""
    ns = load()
    cg = {"1": "/system.slice/steam.service", "2": "/user.slice/user-1000.slice/user@1000.service/session.slice/pipewire.service",
          "3": "/system.slice/android-modem.service", "4": "/system.slice/android-trackingservice.service",
          "5": "/system.slice/quest1-powerbutton.service", "6": "/system.slice/quest1-steamvr.service",
          "7": "/system.slice/quest1-frame-dashboard.service",
          "8": "/user.slice/user-1000.slice/user@1000.service/app.slice/q1screencast.service",
          "9": "/user.slice/user-1000.slice/user@1000.service/session.slice/xdg-desktop-portal.service",
          # units that delegate their cgroup keep their processes in subgroups (q1-memguard's web UI cgroups)
          "10": "/system.slice/steam.service/main", "11": "/system.slice/steam.service/webui",
          "12": "/system.slice/quest1-frame-dashboard.service/webui", "13": "/system.slice/steam.service-other"}
    real_open = open

    def fake_open(path, *a, **k):
        if str(path).startswith("/proc/") and str(path).endswith("/cgroup"):
            from io import StringIO
            return StringIO("1:freezer:/\n0::%s\n" % cg[str(path).split("/")[2]])
        return real_open(path, *a, **k)
    with patch("builtins.open", fake_open):
        # the sound server stays awake: the charging sound plays while asleep (2026-12-16)
        assert [p for p in sorted(cg, key=int) if ns["app_process"](p)] == ["1", "6", "7", "8", "10", "11", "12"]


def test_wake_worker(tmp_path):
    ns = load()
    ns["LOCK"] = str(tmp_path / "lock")
    order = []
    # the sound beside the stack, not before it (the tracking came back ~3 s late, 2026-12-16)
    stack_started = threading.Event()
    ns["audio_back"] = lambda: order.append("audio with the stack" if stack_started.wait(5) else "audio alone")
    ns["run_stack"] = lambda verb: stack_started.set() or order.append(verb) or "ok"
    assert ns["wake_worker"]("audio", True) == 0
    assert sorted(order) == ["audio with the stack", "wake"], order
    # a failing audio step must not keep the stack from starting
    order.clear()

    def broken():
        raise OSError("no holo-audio")
    ns["audio_back"] = broken
    assert ns["wake_worker"]("audio", True) == 0
    assert order == ["wake"], order


def test_panels_before_the_radios(tmp_path):
    """The flag goes (Monado lights the panels) as soon as the apps are thawed: the radios, the fan and the wake
    worker after (the panels lit 0.6 s after the put-on, 2026-12-16)."""
    w = World([(50, "prox")])
    flag = tmp_path / "flag"
    seen = {}
    for name in ("bt_restore", "spawn_wake", "fan_standby", "wowlan", "clear_alarm"):
        w.m[name].side_effect = lambda *a, n=name: seen.__setitem__(n, flag.exists())  # the last call: the wake
    w.m["thaw_user"].side_effect = lambda: seen.__setitem__("thaw_user", flag.exists())
    w.run(tmp_path)
    assert seen.pop("thaw_user") is True  # thawed while still asleep
    assert seen and not any(seen.values()), seen


def test_rtc_alarm_goes_through_the_device():
    """sysfs has no wakealarm file with this PMIC's driver: the alarms were never set, and no sleep was ever woken for its
    battery check (53 sleeps, 2026-12-23). The clock runs from 1970 on this headset, its date is of no use."""
    ns = load()
    calls = []
    ns["fcntl"] = Mock(ioctl=lambda fd, req, data: calls.append((req, data)))
    ns["read_int"] = lambda path, default=0: 73395237 # 1972-04-29 11:33:57
    with patch.object(os, "open", return_value=5) as opened, patch.object(os, "close"):
        assert ns["set_alarm"](64) == 73395301
        ns["clear_alarm"]()
    assert opened.call_args.args[0] == "/dev/rtc0"
    assert [req for req, _ in calls] == [0x4028700F] * 2 # RTC_WKALM_SET, a 40 byte struct
    on, off = (ns["struct"].unpack("<BB2x9i", data) for _, data in calls)
    assert on[:8] == (1, 0, 1, 35, 11, 29, 3, 72) and off[0] == 0, (on, off)


def test_sound_closed_for_the_suspend(tmp_path):
    """The output, always running, kept the audio DSP and the SoC's crystal awake in every sleep (#102): closed before each
    suspend (the charging sound opens it again), and open again after the wake. A PipeWire with a game's sound opens a
    suspended node again at once: only the devices shut to it keep them closed (ten sleeps with a stream, 2026-12-23)."""
    devs = [tmp_path / "p", tmp_path / "c"]
    for d in devs:
        d.write_text("")
    modes = {}
    is_open = [True]

    def as_user(*cmd, data=None):
        if cmd[0] == "pacat" or cmd[1].startswith("suspend"): # the frozen game's stream runs the graph again
            is_open[0] = all(modes.get(str(d), 0o660) == 0o660 for d in devs)
        return True
    w = World([(10, "smp2p"), (100, "button")])
    w.ns.update(PCM_DEVS=tuple(map(str, devs)), sound_open=lambda: is_open[0], as_user=as_user)
    kernel = w.ns["suspend"]

    def suspend():
        assert not is_open[0]
        if w.suspends == 0: # the charging sound, after the first one
            assert w.ns["sound_back"]() and is_open[0]
        return kernel()
    w.ns["suspend"] = suspend
    with patch.object(os, "chmod", lambda path, mode: modes.__setitem__(str(path), mode)):
        w.run(tmp_path)
        assert w.suspends == 2 and not is_open[0]
        w.m["spawn_wake"].assert_called_once_with("audio", True)
        assert w.ns["sound_back"]() and is_open[0] and set(modes.values()) == {0o660}
    # a suspend that the kernel refused, then the button: it can refuse with the devices suspended already, the codec reset
    # and the speakers off (2026-12-25), so the whole of the sound comes back, as after a real sleep
    for close in (lambda: True, lambda: False):
        w = World([(5, "button")])
        w.ns.update(sound_close=close, suspend=lambda: (False, None))
        w.run(tmp_path)
        w.m["spawn_wake"].assert_called_once_with("audio", True)
    # closed, and no suspend tried after it: only opened again
    w.ns.update(LOCK=str(tmp_path / "lock"), run_stack=Mock(return_value="ok"), sound_back=Mock(), audio_back=Mock())
    w.ns["wake_worker"]("sound", True)
    w.ns["sound_back"].assert_called_once()
    w.ns["audio_back"].assert_not_called()


def test_a_moment_held_is_tried_again_soon(tmp_path):
    """The MCU holds the system 2 s after its stack stopped: the next try came 10 s later, awake at 450 mA."""
    w = World([(100, "button")])
    tried = []
    w.ns["held_wakeup_sources"] = lambda: tried.append(w.t) or (["spi12.0"] if w.t < 5 else [])
    w.run(tmp_path)
    assert w.suspends == 1 and tried[-1] <= 6, tried
    # held for good: every 10 s after the first ones
    w = World([(500, "button")])
    tried.clear()
    w.ns["held_wakeup_sources"] = lambda: tried.append(w.t) or ["spi12.0"]
    w.run(tmp_path)
    assert w.suspends == 0 and len(tried) < 65, len(tried)


def test_log_says_how_long_the_soc_slept(tmp_path):
    """The lowest modes of the whole SoC (#102), from the RPM's counters, in the sleep log: a sleep that misses them shows."""
    stats = tmp_path / "rpm_stats"
    text = ("RPM Mode:vlow\n\t count:0\ntime in last mode(msec):0\ntime since last mode(sec):1\n"
            "actual last sleep(msec):0\nclient votes: 0x01030103\n\nRPM Mode:vmin\n\t count:16\n"
            "time in last mode(msec):0\ntime since last mode(sec):0\nactual last sleep(msec):%d\nclient votes: 0x0\n")
    stats.write_text(text % 1000)
    w = World([(100, "button")])
    w.ns["RPM_STATS"] = str(stats)
    kernel = w.ns["suspend"]
    w.ns["suspend"] = lambda: stats.write_text(text % 42000) and kernel()
    line = w.run(tmp_path)
    assert "SoC at its lowest 41 s" in line, line


def test_kernel_powers_the_shared_camera_phy_down():
    """Meta's stack stopped or crashed with the cameras on: two of the four share a PHY, one release left its clocks and the
    SoC's crystal on in every sleep until the next reboot (2026-12-23)."""
    assert 'kernel apply "$P/kernel/camera-csiphy-release.patch"' in (Path(ROOT) / "tools/build-boot.sh").read_text(encoding="utf-8")
    patch = (Path(ROOT) / "kernel/camera-csiphy-release.patch").read_text(encoding="utf-8")
    assert "+\t\t} while (!rc && csiphy_dev->ref_count);\n" in patch


def test_nudge_writes_the_values_back():
    """The nudge after a wake writes another value, then the control's own values back (amixer cget's "  : values="
    line, not the channel count of the line before: "Speaker Volume" was left at 2,0, the sound quiet, 2026-12-16)."""
    ns = load()
    out = ("numid=2718,iface=MIXER,name='Speaker Volume'\n"
           "  ; type=INTEGER,access=rw---R--,values=2,min=0,max=31,step=0\n"
           "  : values=23,23\n"
           "  | dBscale-min=-17.25dB,step=0.75dB,mute=0\n")
    writes = []
    ns["amixer"] = lambda card, *a: writes.append(a[-1])
    with patch.object(subprocess, "run", return_value=Mock(stdout=out)):
        ns["nudge"]("0", ["Speaker Volume"])
    assert writes == ["0,0", "23,23"], writes


def test_bt_uart_suspends_while_asleep(tmp_path):
    """While Bluetooth is blocked the UART's runtime PM is back to auto, so its port lets the first suspend attempt
    through; "on" again before the adapter is unblocked (2026-12-16: every sleep's first try was refused)."""
    ns = load()
    rf = tmp_path / "rfkill0"
    rf.mkdir()
    for k, v in (("name", "hci0"), ("type", "bluetooth"), ("soft", "0")):
        (rf / k).write_text(v)
    uart = tmp_path / "uart"
    (uart / "power").mkdir(parents=True)
    (uart / "power" / "control").write_text("on")
    ns["BT_UART"] = str(uart)
    order = []
    real_write = ns["write"]

    def write(path, value):
        order.append((os.path.basename(os.path.dirname(path)) + "/" + os.path.basename(path), value))
        return real_write(path, value)
    ns["write"] = write
    powered = [True]
    ns["bt_powered"] = lambda: powered[0]

    def power(on):
        order.append(("bluez", on))
        # BlueZ turns the adapter on only once its rfkill is off
        powered[0] = on and (rf / "soft").read_text() == "0"
    ns["bt_power"] = power
    with patch.object(ns["glob"], "glob", return_value=[str(rf)]):
        off = ns["bt_block"]()
        assert (uart / "power" / "control").read_text() == "auto" and (rf / "soft").read_text() == "1"
        ns["bt_restore"](off)
    assert (uart / "power" / "control").read_text() == "on" and (rf / "soft").read_text() == "0"
    # the devices are disconnected before the radio goes: a chip with links left keeps its UART busy, and no suspend
    # goes through (2026-12-19)
    assert order == [("bluez", False), ("rfkill0/soft", "1"), ("power/control", "auto"), ("power/control", "on"),
                     ("rfkill0/soft", "0"), ("bluez", True)], order
    assert powered[0]
    # turned off by the user (Steam's switch) before the sleep: left off
    powered[0] = False
    order.clear()
    with patch.object(ns["glob"], "glob", return_value=[str(rf)]):
        ns["bt_restore"](ns["bt_block"]())
    assert not powered[0] and ("bluez", True) not in order


def test_suspend_stats(tmp_path):
    """The kernel's file names the device that refused (the log said "? ?", 2026-12-19)."""
    ns = load()
    f = tmp_path / "suspend_stats"
    f.write_text("success: 34\nfail: 43\nfailed_suspend_noirq: 42\nfailures:\n"
                 "  last_failed_dev:\tc171000.uart\n\t\t\tc171000.uart\n  last_failed_errno:\t-16\n\t\t\t-16\n")
    ns["SUSPEND_STATS"] = str(f)
    assert ns["suspend_stats"]() == {"success": "34", "fail": "43", "last_failed_dev": "c171000.uart",
                                     "last_failed_errno": "-16"}


def test_the_log_names_what_refused_a_suspend(tmp_path):
    """-EBUSY with no device is a wakeup that came while the devices went down: the log said "refused ? -16" (#186)."""
    ns = load()
    stats, sources = tmp_path / "suspend_stats", tmp_path / "wakeup_sources"
    old = "success: 3\nfail: 1\nfailed_suspend: 0\nfailed_suspend_noirq: %d\nfailures:\n  last_failed_dev:\tuart\n  last_failed_errno:\t-16\n"
    row = "name\tactive_count\tevent_count\twakeup_count\texpire_count\tactive_since\n%s"
    rows = "wlan  \t1\t%d\t0\t0\t0\nbattery\t1\t5\t0\t0\t0\n"
    ns.update(SUSPEND_STATS=str(stats), WAKEUP_SOURCES=str(sources), irq_name=lambda irq: "Edge WLAN_CE_2")
    stats.write_text(old % 1)
    sources.write_text(row % (rows % 7))
    before, failures = ns["wakeup_events"](), ns["driver_failures"]()
    assert before == {"wlan": 7, "battery": 5} and failures == 1
    sources.write_text(row % (rows % 9))
    assert ns["refused_by"](before, failures) == "wlan -16"  # not "uart", an older failure's name
    ns["read"] = lambda path, default="", read=ns["read"]: "57" if path.endswith("pm_wakeup_irq") else read(path, default)
    assert ns["refused_by"](before, failures) == "Edge WLAN_CE_2+wlan -16"
    stats.write_text(old % 2)
    assert ns["refused_by"](before, failures) == "uart -16"
    w = World([(30, "button")])
    w.ns["suspend"] = lambda: (False, "wlan -16")
    assert "kept awake by {'refused wlan -16': " in w.run(tmp_path)


def powerbutton():
    ns = {"__name__": "test"}
    exec(helper("frame-mode", "quest1-powerbutton"), ns)
    return ns


def test_the_power_button_calls_a_command_we_install():
    """It called /usr/bin/steam, which only the development headset had: on an installed one each press ended the service and
    nothing slept (2026-12-23). A Steam that cannot be called must not end it either."""
    ns = powerbutton()
    calls = []
    ns["subprocess"] = Mock(Popen=lambda args, **k: calls.append(args))
    ns["steam"]("steam://shortpowerpress")
    [(command, url)] = calls
    assert url == "steam://shortpowerpress"
    session = (SOURCE.parent / "holo-steam-session.sh").read_text(encoding="utf-8")
    assert f"cat > {command} <<" in session and f"chmod 755 {command}\n" in session
    assert "-ifrunning" in session.split(f"cat > {command} <<", 1)[1].split("\nEOF", 1)[0]
    ns["subprocess"] = Mock(Popen=Mock(side_effect=FileNotFoundError))
    ns["steam"]("steam://shortpowerpress")


def test_autosleep_after_steams_time_off_the_head():
    """Steam's "sleep after" setting, counted from when the headset was taken off: Steam's own timer counts its
    logind session's idle time, and Steam runs in none here, so it never fired (2026-12-16)."""
    a = powerbutton()["AutoSleep"]()
    t = 100.0
    assert not a.tick(t, None, 60, False, 0)            # worn
    assert not a.tick(t + 1, 1.0, 60, False, 0)         # taken off 1 s ago
    assert not a.tick(t + 59, 59.0, 60, False, 0)
    assert a.tick(t + 61, 61.0, 60, False, 0)           # 60 s off the head: sleep
    assert not a.tick(t + 63, 63.0, 60, False, 0)       # once
    assert not a.tick(t + 70, 70.0, 60, True, 0)        # asleep
    woke = t + 200                                      # woken by the button, still off the head
    assert not a.tick(woke + 30, 230.0, 60, False, woke)
    assert a.tick(woke + 61, 261.0, 60, False, woke)    # the full time again after the wake
    assert not a.tick(woke + 70, None, 60, False, woke) # put on
    assert not a.tick(woke + 80, 5.0, 60, False, woke)  # off again: counts from this removal
    assert a.tick(woke + 136, 61.0, 60, False, woke)
    b = powerbutton()["AutoSleep"]()
    assert not b.tick(t + 1000, 900.0, 0, False, 0)     # 0: never


def test_autosleep_reads_steams_setting(tmp_path):
    ns = powerbutton()
    cfg = tmp_path / "config.vdf"
    cfg.write_text('"InstallConfigStore"\n{\n\t"system"\n\t{\n\t\t"IdleSuspendACSeconds"\t\t"0"\n'
                   '\t\t"IdleSuspendBatterySeconds"\t\t"60"\n\t}\n}\n')
    ns["STEAM_CONFIG"] = str(cfg)
    assert ns["idle_settings"]() == (60, 0)
    ns["STEAM_CONFIG"] = str(tmp_path / "none")
    assert ns["idle_settings"]() == (0, 0)


def test_read_binary_file(tmp_path):
    """--report reads debugfs stats files whole: one holds bytes that are not UTF-8 (2026-12-16, a crash)."""
    ns = load()
    p = tmp_path / "stats"
    p.write_bytes(b"RPM Mode:vmin\n\x81\x8d\xef\x01 count:0\n")
    assert ns["read"](str(p)).startswith("RPM Mode:vmin")


def test_a_stack_that_answered_nothing_is_woken_both_ways(tmp_path):
    """Its stop failed or took too long: part of it may be stopped, or none. Until 2026-12-22 it counted as left running,
    and what had been stopped stayed so after the wake."""
    w = World([(100, "button")], stack=None)
    w.run(tmp_path)
    assert w.suspends == 0
    w.m["spawn_wake"].assert_called_once_with(None, True)
    assert "SIGUSR1" in [c.args[0] for c in w.m["tracking"].call_args_list]
    # stopped for sure: the stack's own wake only
    w = World([(100, "button")])
    w.run(tmp_path)
    w.m["spawn_wake"].assert_called_once_with("audio", True)
    assert "SIGUSR1" not in [c.args[0] for c in w.m["tracking"].call_args_list]
