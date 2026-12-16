"""quest1-standby (device/holo-frame-mode.sh): the awake standby and the kernel suspend, with simulated events.

No headset: the script is taken out of the heredoc that installs it, and its sysfs and systemd calls are replaced. What
only the headset can check is listed in docs/sleep.md ("Not tested").
"""
import os
import subprocess
import sys
from pathlib import Path
from unittest.mock import Mock, patch


from conftest import ROOT

SOURCE = Path(ROOT) / "device" / "holo-frame-mode.sh"


def helper(area, name):
    source = SOURCE.read_text()
    return source.split(f"cat > /usr/local/sbin/{name} <<", 1)[1].split("\n", 1)[1].split("\nEOF", 1)[0]


def load():
    """The script's namespace. It imports fcntl, which Windows lacks: a stub there (the tests replace its lock)."""
    ns = {"__name__": "test"}
    stub = {} if sys.platform != "win32" else {"fcntl": Mock()}
    with patch.dict(sys.modules, stub):
        exec(helper("frame-mode", "quest1-standby"), ns)
    return ns


def linux_calls():
    """CLOCK_BOOTTIME and O_NONBLOCK are Linux's: macOS and Windows lack one or both."""
    return patch.object(os, "O_NONBLOCK", 0, create=True)


def test_standby(tmp_path):
    root = tmp_path
    ns = load()
    ns.update(FLAG=str(root / "flag"), devices=lambda: [], tracking=Mock(), boottime=lambda: 0.0)
    assert ns["main"]() == 1
    ns["tracking"].assert_not_called()
    ns.update(devices=lambda: ["button"], power_pressed=lambda *args: True, deep_sleep=lambda: False)
    with patch.object(os, "open", return_value=1), linux_calls():
        assert ns["main"]() == 0
    assert [c.args[0] for c in ns["tracking"].call_args_list] == ["SIGUSR2", "SIGUSR1"]
    assert not (root / "flag").exists()


def test_sleep(tmp_path):
    root = tmp_path
    """quest1-standby with the kernel suspend: stack stopped, spurious wakeups, battery check, wake by the button."""
    def session(setting, irqs, caps, expect_poweroff, stack_word="stopped", due=None):
        ns = load()
        (root / "setting").write_text(setting)
        clock = iter(range(0, 100000, 5))
        names = dict(irqs)
        resumes = iter([(True, i) for i, _ in irqs])
        batt = iter(caps)
        mocks = {n: Mock() for n in ("fan_standby", "record", "spawn_wake", "tracking")}
        alarms = {"due": False} # an RTC wakeup makes the alarm due until it is set again
        ns.update(FLAG=str(root / "flag"), SETTING=str(root / "setting"), devices=lambda: ["button"],
                  held_wakeup_sources=lambda: [], boottime=lambda: next(clock), irq_name=lambda i: names[i],
                  suspend=lambda: next(resumes), set_alarm=lambda s: alarms.update(due=False) or 10**9,
                  clear_alarm=lambda: None, alarm_due=lambda a: alarms["due"], run_stack=lambda v: stack_word if v == "sleep" else "ok",
                  lock_wait=lambda *a: (Mock(), False), **mocks)
        wakes = [i for i, _ in irqs]
        calls = {"suspends": 0}
        real_suspend = ns["suspend"]

        def suspend():
            calls["suspends"] += 1
            ns["_last"] = wakes[calls["suspends"] - 1]
            alarms["due"] = alarms["due"] or names[ns["_last"]] == "rtc"
            return real_suspend()

        def quick(fds, t0, timeout):
            # a press only comes after the wakeup named pm8998_pon
            return calls["suspends"] > 0 and names[ns["_last"]] == "pm8998_pon" and timeout is not None

        ns.update(suspend=suspend, power_pressed=quick, battery=lambda: {"cap": next(batt), "uah": -1, "charging": False})
        if due is not None:
            answers = iter(due)
            ns["alarm_due"] = lambda a: next(answers, False)
        ns["_last"] = None
        env = {"QUEST1_STANDBY_MAX": "200"} if stack_word == "none" else {}
        with patch.object(os, "open", return_value=1), patch.object(subprocess, "run") as run, \
                patch.dict(os.environ, env), linux_calls():
            assert ns["main"]() == 0
        poweroff = [c for c in run.call_args_list if c.args[0][:1] == ["systemctl"] and "poweroff.target" in c.args[0]]
        assert bool(poweroff) == expect_poweroff, run.call_args_list
        return ns, mocks, calls

    # syncboss wakeup, RTC check (50 %), then the button: stack woken and audio redone, fan released
    ns, m, calls = session("deep check=60 lowbat=5\n", [(10, "syncboss-wakeup"), (11, "rtc"), (12, "pm8998_pon")],
                           [80, 50, 80], False)
    assert calls["suspends"] == 3
    assert [c.args[0] for c in m["tracking"].call_args_list] == ["SIGUSR2"]
    assert [c.args[0] for c in m["fan_standby"].call_args_list] == [True, False]
    m["spawn_wake"].assert_called_once_with(True, True)
    line = m["record"].call_args.args[0]
    assert "button 1 rtc 1 other 1" in line and "stack stopped" in line, line
    assert not (root / "flag").exists()
    # the RTC check finds the battery empty: no wake worker, power off
    ns, m, calls = session("deep check=60 lowbat=5\n", [(11, "rtc")], [80, 4, 4], True)
    m["spawn_wake"].assert_not_called()
    assert "POWER OFF" in m["record"].call_args.args[0]
    # the alarm comes due while the system is awake between two suspends (a held wakeup source, the storm guard's
    # pause): the battery is read there too, not only after an RTC wakeup (it was skipped: a storm ran it flat)
    ns, m, calls = session("deep check=60 lowbat=5\n", [(10, "syncboss-wakeup"), (12, "pm8998_pon")], [80, 4, 4],
                           True, due=[False, False, True])
    assert calls["suspends"] == 1
    m["spawn_wake"].assert_not_called()
    assert "POWER OFF" in m["record"].call_args.args[0]
    # lowbat=0 never powers off
    session("deep check=60 lowbat=0\n", [(11, "rtc"), (12, "pm8998_pon")], [80, 1, 1, 1], False)
    # settings: the old one-word file and the new keys
    ns = load()
    ns["SETTING"] = str(root / "s2")
    (root / "s2").write_text("deep\n")
    assert ns["settings"]() == {"deep": True, "check": 1800, "lowbat": 5, "stack": "stop"}
    (root / "s2").write_text("deep check=0 lowbat=x stack=keep junk\n")
    assert ns["settings"]() == {"deep": True, "check": 0, "lowbat": 5, "stack": "keep"}
    (root / "s2").write_text("")
    assert ns["settings"]()["deep"] is False
    # the detached worker after resume: audio first, then the stack
    ns["LOCK"] = str(root / "lock")
    order = []
    ns["audio_back"] = lambda: order.append("audio")
    ns["run_stack"] = lambda verb: order.append(verb) or "ok"
    assert ns["wake_worker"](True, True) == 0
    assert order == ["audio", "wake"], order
    # a failing audio step must not keep the stack from starting
    order.clear()
    def broken():
        raise OSError("no holo-audio")
    ns["audio_back"] = broken
    assert ns["wake_worker"](True, True) == 0
    assert order == ["wake"], order
    # Monado reading SyncBoss itself: the kernel would restart its stream under it, so no suspend at all
    ns, m, calls = session("deep check=60\n", [(10, "syncboss-wakeup")], [80, 80], False, stack_word="none")
    assert calls["suspends"] == 0


