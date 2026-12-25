#!/usr/bin/env python3
"""Unit tests for the installer agent's power LED (agent.py: led_*, run_job).

Runs anywhere Python 3 runs (Linux, macOS, Windows; x86_64 or arm64), with the standard library only and no headset:
the LED's sysfs files are faked in a temporary folder, and the build job is a child Python process.

    python3 installer/test_agent_led.py            (or: python3 -m unittest discover -s installer -p 'test_*.py')
"""
import io, os, sys, tempfile, threading, time, unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import agent  # noqa: E402

CHANNELS = ("red", "green", "blue")


class LedTest(unittest.TestCase):
    def setUp(self):
        # never the real /sys/class/leds: on a headset or a Linux PC with an LED, the test would take it over
        self.tmp = tempfile.TemporaryDirectory()
        self.leds = self.tmp.name
        for ch in CHANNELS:
            os.makedirs(os.path.join(self.leds, ch))
            self.write(ch, "trigger", "battery-charging")
            self.write(ch, "brightness", "0")
        agent.led_rainbow = False
        self.saved = (agent.LEDS, agent.LED_FADE_S, dict(agent.state))
        agent.LEDS = self.leds
        agent.LED_FADE_S = 0.2
        self.seen = set()
        self.before = set(threading.enumerate())
        self.stop = threading.Event()
        self.watcher = threading.Thread(target=self.watch, daemon=True)
        self.watcher.start()

    def tearDown(self):
        self.stop.set()
        self.watcher.join(5)
        # the LED's own thread of this test: on a busy PC it could still write its last colour, into the next test's files (2026-12-25)
        # (this test's alone: what other test files left running was waited for too, 5 s each: 3 min of the macOS job)
        for t in set(threading.enumerate()) - self.before:
            t.join(5)
        agent.LEDS, agent.LED_FADE_S = self.saved[0], self.saved[1]
        agent.state.clear()
        agent.state.update(self.saved[2])
        self.tmp.cleanup()

    def write(self, ch, name, value):
        with open(os.path.join(self.leds, ch, name), "w") as f:
            f.write(value)

    def read(self, ch, name):
        with open(os.path.join(self.leds, ch, name)) as f:
            return f.read().strip()

    def rgb(self):
        try:
            return tuple(int(self.read(ch, "brightness")) for ch in CHANNELS)
        except (OSError, ValueError):  # caught between the open and the write of a channel
            return None

    def watch(self):
        while not self.stop.is_set():
            c = self.rgb()
            if c is not None:
                self.seen.add(c)
            time.sleep(0.002)

    def wait_rgb(self, want, timeout=10.0):
        # the steady colour is written by the LED's daemon thread after run_job returns: wait for it
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            if self.rgb() == want:
                return
            time.sleep(0.01)
        self.fail("LED is %r, expected %r" % (self.rgb(), want))

    def wait_fade(self, timeout=10.0):
        # near its white, which no colour of the rainbow is: a slow machine never writes the exact white of a 0.2 s fade
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            c = self.rgb()
            if c is not None and min(c) > agent.LED_TOP * 0.6:
                return
            time.sleep(0.002)
        self.fail("LED is %r, expected the fade's white" % (self.rgb(),))

    def job(self, code):
        return [sys.executable, "-c", code]

    def test_build_fades_then_green(self):
        agent.run_job("install", self.job("import time; time.sleep(0.5)"))
        self.assertEqual(agent.state["rc"], 0)
        self.wait_rgb(agent.LED_DONE)
        self.assertIn(agent.LED_WHITE, self.seen)
        # colours on the way, not two that take turns; the app shows the last one written
        self.assertGreater(len(self.seen), 4)
        self.assertTrue(all(c[2] == agent.LED_TOP for c in self.seen - {(0, 0, 0), agent.LED_DONE} if c[2] > c[0]))
        self.assertEqual(agent.led_now, agent.LED_DONE)
        for ch in CHANNELS:
            self.assertEqual(self.read(ch, "trigger"), "none")

    def test_build_failure_red(self):
        agent.run_job("install", self.job("import sys, time; time.sleep(0.2); sys.exit(3)"))
        self.assertEqual(agent.state["rc"], 3)
        self.wait_rgb(agent.LED_FAILED)

    def test_prepare_leaves_led(self):
        agent.run_job("prepare", self.job("import time; time.sleep(0.2)"))
        self.assertEqual(agent.state["rc"], 0)
        time.sleep(0.1)
        self.assertEqual(self.seen, {(0, 0, 0)})
        for ch in CHANNELS:
            self.assertEqual(self.read(ch, "trigger"), "battery-charging")

    def test_the_fade(self):
        agent.LED_FADE_S = 1.0
        self.assertEqual(agent.led_colour(0), agent.LED_WHITE)
        self.assertEqual(agent.led_colour(0.5), agent.LED_BLUE)
        self.assertEqual(agent.led_colour(1.0), agent.LED_WHITE)

    def press(self, *values):
        pack = agent.EVENT.pack
        agent.power_presses(io.BytesIO(b"".join(pack(0, 0, agent.EV_KEY, agent.KEY_POWER, v) + pack(0, 0, 0, 0, 0) for v in values)))

    def test_the_power_button_turns_the_rainbow_on_and_off(self):
        self.press(1, 0)
        self.assertFalse(agent.led_rainbow)  # nothing fades: nothing to turn
        done = threading.Event()
        t = threading.Thread(target=agent.led_fade, args=(done,), daemon=True)
        self.addCleanup(done.set)  # a failure here must not leave it: Python would never end (15 min on GitHub, 2026-12-25)
        t.start()
        self.wait_fade()
        self.press(1, 2, 0)  # held for a moment, let go: one press
        self.assertTrue(agent.led_rainbow)
        end = time.monotonic() + 10
        hues = lambda: {tuple(v > 35 for v in c) for c in self.seen if max(c) == agent.LED_TOP and min(c) == 0}  # noqa: E731
        while len(hues()) < 6 and time.monotonic() < end:
            time.sleep(0.02)
        self.assertGreaterEqual(len(hues()), 6)  # red, yellow, green, cyan, blue, magenta
        self.press(1, 0)
        self.assertFalse(agent.led_rainbow)
        self.wait_fade()
        self.press(1)
        agent.state["rc"] = 0
        done.set()
        t.join(5)
        self.assertEqual(self.rgb(), agent.LED_DONE)  # the end is told as ever
        self.assertEqual(agent.led_works, 0)

    def test_colours_scaled_to_top(self):
        for c in (agent.LED_WHITE, agent.LED_BLUE, agent.LED_DONE, agent.LED_FAILED):
            self.assertTrue(all(0 <= v <= agent.LED_TOP <= 255 for v in c), c)

    def test_no_led_files(self):
        # an agent run on a PC: no LED, the writes are skipped and the job still runs
        agent.LEDS = os.path.join(self.leds, "missing")
        agent.run_job("install", self.job("pass"))
        self.assertEqual(agent.state["rc"], 0)


if __name__ == "__main__":
    unittest.main()
