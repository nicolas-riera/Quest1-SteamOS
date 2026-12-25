#!/usr/bin/python3
"""powerups.py N OUT: N changes of the panels to 104 Hz while a stream runs, each looked at: did the first power-up do? As root on the headset, during a stream whose PC asks for 104,
with Monado built with tick-record.patch. vrlink's rate is held at 72 or 90 on the headset for 3.5 s, then 104 is written. Held: the PC writes its own again within the 1.5 s that
a rate has to stand before the panels are powered down for it, so written once it changed nothing (2026-12-25).

OUT: for each power-up the vsyncs' distances as they came and the rate Monado had measured at each, and the display clocks as the kernel has them, right after a good one and
at the moment the kernel says "enabling timegen" timed out (issue #181): the generator had no pixel clock, and which clock it was that did not run is the question."""
import os, re, struct, subprocess, sys, threading, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import startmon

CLK = "/sys/kernel/debug/clk/"
CLOCKS = ("dsi0pll_vco_clk", "dsi0pll_bitclk_src", "dsi0pll_pclk_src", "dsi0pll_pclk_src_mux", "dsi0pll_pclk_mux", "dsi0pll_byteclk_src", "dsi0pll_byteclk_mux", "pclk0_clk_src", "byte0_clk_src",
          "mmss_mdss_pclk0_clk", "mmss_mdss_byte0_clk", "mmss_mdss_pclk1_clk", "mmss_mdss_byte1_clk", "mmss_mdss_mdp_clk", "mmss_mdss_vsync_clk")


def clocks():
    out = []
    for c in CLOCKS:
        v = [startmon.first(CLK + c + "/" + f).strip().replace("\n", " ")[:40] for f in ("rate", "enable", "parent")]
        # (measured by the clock controller's own counter: the leaves only, as hzrates.py does with the panels on)
        m = startmon.first(CLK + c + "/measure").strip() if c.startswith("mmss_") else ""
        out.append("%s rate %s, enabled %s, parent %s%s" % (c, *v, ", measured " + m if m else ""))
    return out


def periods(ticks, after, count=60):
    """"HZ:MS ..." for the vsyncs after a power-up: the rate Monado had, the time since the one before"""
    t = [x for x in ticks if x[0] >= after][:count]
    return " ".join("%d:%.2f" % (b[4], (b[0] - a[0]) * 1000) for a, b in zip(t, t[1:]))


def main():
    n, out = int(sys.argv[1]), open(sys.argv[2], "a")
    say = lambda *a: (print(*a, flush=True), print(*a, file=out, flush=True))
    faults = []

    def watch():
        k = open("/dev/kmsg", "rb", buffering=0)
        os.lseek(k.fileno(), 0, os.SEEK_END)
        while True:
            try:
                l = os.read(k.fileno(), 8192).decode(errors="replace")
            except OSError:
                continue
            if "enabling timegen" in l:
                faults.append((time.monotonic(), clocks()))
    threading.Thread(target=watch, daemon=True).start()
    good = None
    bad = []
    for i in range(n):
        since, t0, seen = time.time(), time.monotonic(), len(faults)
        rate = lambda hz: startmon.sh(*startmon.USER, "/usr/local/bin/vset", "vrlink.client", "preferredRefreshRate", str(hz))
        while time.monotonic() - t0 < 3.5:
            rate(89.773 if i % 2 else 71.818)
        rate(103.738)
        time.sleep(5.5)
        j = startmon.sh("journalctl", "-u", "monado", "-o", "cat", "--no-pager", "--since", "@%.3f" % since)
        ups = re.findall(r"refresh rate: (\d+) Hz asked for \(power_on_fps\)", j)
        dark = re.findall(r"down and up in (\d+) ms", j)
        wrong = re.findall(r"came up wrong[^\n]*|does not hold[^\n]*|no vsync at[^\n]*", j)
        ticks = [x for x in startmon.read_ticks() if x[0] >= t0 - 0.2]
        holes = [b[0] for a, b in zip(ticks, ticks[1:]) if b[0] - a[0] > 0.3]
        ran = [x[4] for x in ticks[-20:]]
        ok = ups.count("104") == 1 and not wrong and ran and ran[-1] == 104
        bad += [] if ok else [i + 1]
        say("%s %2d: %d first, then 104: power-ups to %s, dark %s ms, Monado's rate at the end %s%s" % (
            "PASS" if ok else "FAIL", i + 1, 90 if i % 2 else 72, " ".join(ups) or "none", " ".join(dark) or "0", ran[-1] if ran else "none", "; " + "; ".join(wrong) if wrong else ""))
        for h in holes:
            print("   vsyncs from %+.2f s: %s" % (h - t0, periods(ticks, h)), file=out, flush=True)
        if len(faults) > seen:
            say("   #181: the clocks at the fault")
            for l in faults[-1][1]:
                say("     " + l)
        elif ok and good is None:
            good = clocks()
            say("   the clocks after a good one")
            for l in good:
                say("     " + l)
    say("%d changes, %d not right: %s; #181 seen %d times" % (n, len(bad), bad, len(faults)))


if __name__ == "__main__":
    main()
