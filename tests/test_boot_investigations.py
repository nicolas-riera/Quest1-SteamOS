"""Tests of the six boot investigations (tools/boot_investigations/analysis.py, tools/boot-investigate.py,
tools/headset-dev/boot-{capture,io,mem}.py) and of the markers they read from initrd/init, q1splash and
the Vulkan layer. Run without a headset; the measurements themselves are on the headset (AGENTS.md s6).
"""
import json
import os
import shutil
import subprocess
import sys
from pathlib import Path

import pytest

from conftest import ROOT

sys.path.insert(0, os.path.join(ROOT, "tools"))
from boot_investigations import analysis  # noqa: E402

TOOLS = Path(ROOT) / "tools"
SCRIPTS = [TOOLS / "boot-investigate.py", TOOLS / "headset-dev/boot-capture.py",
           TOOLS / "headset-dev/boot-io.py", TOOLS / "headset-dev/boot-mem.py"]


def test_initramfs_phases_direct_and_loop_compare():
    direct = """
[    3.088690] holo-init: mode=holo
[    3.088700] holo-init: phase=start t=3.088690
[    3.100000] holo-init: phase=gadget t=3.100000
[    3.110000] holo-init: phase=network t=3.110000
[    3.115000] holo-init: phase=discover-start t=3.115000
[    3.116000] holo-init: userdata=/dev/sda10
[    3.116100] holo-init: phase=discover t=3.116000
[    3.116200] holo-init: phase=mount-start t=3.116000
[    3.121000] holo-init: phase=userdata-mounted t=3.121000
[    3.122000] holo-init: root: userdata
[    3.122100] holo-init: phase=root t=3.122000 root=userdata
[    3.125000] holo-init: phase=handoff-start t=3.125000
[    3.200000] holo-init: phase=switch-root t=3.200000
[    3.300000] systemd[1]: System hostname set.
"""
    loop = """
[    3.088690] holo-init: mode=holo
[    3.088700] holo-init: phase=start t=3.088690
[    3.100000] holo-init: phase=gadget t=3.100000
[    3.110000] holo-init: phase=network t=3.110000
[    3.116000] holo-init: userdata=/dev/sda10
[    3.116100] holo-init: phase=discover t=3.116000
[    3.116200] holo-init: phase=mount-start t=3.116000
[    3.121000] holo-init: phase=userdata-mounted t=3.121000
[    3.122000] holo-init: phase=loop-start t=3.122000
[    3.450000] holo-init: phase=loop-mounted t=3.450000
[    3.451000] holo-init: root: holo.img
[    3.451100] holo-init: phase=root t=3.451000 root=holo.img
[    3.460000] holo-init: phase=handoff-start t=3.460000
[    3.540000] holo-init: phase=switch-root t=3.540000
[    3.640000] systemd[1]: System hostname set.
"""
    d = analysis.parse_initramfs(direct)
    l = analysis.parse_initramfs(loop)
    assert d["format"] == "phases" and d["root_kind"] == "userdata"
    assert d["missing_markers"] == []
    assert d["total_to_systemd_s"] == pytest.approx(3.3)
    assert d["phases"]["userdata-mounted"] == 3.121
    assert "loop setup & mount" not in [s["name"] for s in d["stages"]]
    its = {s["name"]: s["ms"] for s in l["stages"]}
    assert l["root_kind"] == "holo.img"
    assert its["loop setup & mount"] == pytest.approx(329.0)
    assert l["missing_markers"] == []
    comp = analysis.compare_initramfs([("direct", d), ("loop", l)])
    row = next(r for r in comp["rows"] if r["stage"] == "loop setup & mount")
    assert row["direct"] is None and row["loop"] == pytest.approx(329.0)
    assert comp["total_to_systemd_s"]["loop"] == pytest.approx(3.64)


def test_initramfs_legacy_and_failures():
    legacy = """
[    1.000000] holo-init: mode=holo
[    1.100000] holo-init: gadget on dummy_udc
[    1.200000] holo-init: usb0 up
[    1.300000] holo-init: userdata=/dev/sda10
[    1.400000] holo-init: root: holo.img
[    1.500000] holo-init: switching to holo
[    1.700000] systemd[1]: Started.
"""
    rep = analysis.parse_initramfs(legacy)
    assert rep["format"] == "legacy"
    assert rep["phases"]["gadget"] == 1.1
    assert rep["phases"]["root"] == 1.4
    assert any("predates" in w for w in rep["warnings"])
    assert rep["total_to_systemd_s"] == pytest.approx(1.7)
    failed = analysis.parse_initramfs(
        "[ 1.0] holo-init: mode=shell\n[ 1.1] holo-init: gadget bind FAILED\n"
        "[ 1.2] holo-init: holo mount failed, staying in initramfs\n")
    assert "USB gadget bind failed" in failed["warnings"]
    assert "initramfs logged 'holo mount failed'" in failed["warnings"]
    assert failed["root_kind"] is None


def test_visual_timeline_and_warnings():
    log = """
[    3.385000] q1logo: logo on the panels
[   10.000000] q1splash: cached first frame on the panels
[   10.500000] q1splash: first animated frame on the panels
[   15.000000] q1splash: 270 frames shown, 0 failed commits
[   15.100000] q1logo: handed over to q1splash
[   20.000000] q1splash: panels handed over with the last frame
[   25.000000] direct scanout: on the panels (Monado pauses its compositing)
"""
    rep = analysis.parse_visual(log)
    assert rep["kernel_to_initramfs_logo_ms"] == pytest.approx(3385.0)
    assert rep["initramfs_logo_to_first_animated_ms"] == pytest.approx(7115.0)
    assert rep["first_animated_to_handover_ms"] == pytest.approx(9500.0)
    assert rep["initramfs_logo_to_steamvr_ms"] == pytest.approx(21615.0)
    assert rep["frames"] == {"frames": 270, "failed": 0}
    assert rep["warnings"] == []

    blank = """
[    2.0] q1logo: logo on the panels
[    3.0] q1logo: panels blanked (no boot animation in time)
[    4.0] q1splash: first animated frame on the panels
[   65.0] q1splash: panels blanked (nothing shown in time)
[   66.0] q1splash: 0 frames shown, 2 failed commits
"""
    rep = analysis.parse_visual(blank)
    assert any("blanked the panels" in w for w in rep["warnings"])
    assert any("timeout reached" in w for w in rep["warnings"])
    assert any("failed commits" in w for w in rep["warnings"])
    assert any("no cached first frame" in w for w in rep["warnings"])
    assert analysis.parse_visual("[ 1.0] unrelated line\n")["warnings"] == [
        "no boot animation markers in this log"]


def test_blanking_timeouts_preserved_and_markers_present():
    timeouts = analysis.blanking_timeouts_from_sources(ROOT)
    assert timeouts == {"splash_hold_s": 60, "logo_give_up_s": 90}
    splash = (Path(ROOT) / "src/q1splash/q1splash.c").read_text(encoding="utf-8")
    assert "q1splash: cached first frame on the panels" in splash
    assert "q1splash: first animated frame on the panels" in splash
    init = (Path(ROOT) / "initrd/init").read_text(encoding="utf-8")
    for p in ("start", "gadget", "network", "discover", "mount-start", "userdata-mounted",
              "loop-start", "loop-mounted", "root", "handoff-start", "switch-root"):
        assert "phase " + p in init, p
    assert init.index("phase start") < init.index("phase root") < init.index("phase switch-root")


def test_services_flags_and_chains():
    sockets_text = "kobject-uevent 1 systemd-udevd-kernel.socket systemd-udevd.service\n"
    assert analysis.parse_sockets_lines(sockets_text) == [
        {"listen": "kobject-uevent 1", "unit": "systemd-udevd-kernel.socket",
         "activates": "systemd-udevd.service"}]
    dbus = analysis.parse_dbus_service_file("[D-BUS Service]\nName=org.example.Foo\nSystemdService=example.service\n")
    assert dbus == {"name": "org.example.Foo", "systemd_service": "example.service"}

    def u(name, start=None, state="inactive", **kw):
        d = {"Id": name, "ActiveState": state, "SubState": "dead", "Description": kw.pop("desc", name)}
        if start is not None:
            d["ExecMainStartTimestampMonotonic"] = str(int(start * 1e6))
            d["ActiveState"] = "active"
        d.update(kw)
        return d

    units = [
        u("multi-user.target", 5.0, "active"),
        u("basic.target", 4.0, "active"),
        u("steam.service", 8.0, "active", After="basic.target", Requires="basic.target"),
        u("used.service", 6.0, "active", After="basic.target,steam.service"),
        u("unused.socket", state="inactive"),
        u("unused-dbus.service", state="inactive", BusName="org.example.Bar"),
        u("unused-timer.service", state="inactive"),
        u("unused-offline.service", state="inactive", After="network-online.target",
          Description="waits for the network"),
        u("unused-recovery.service", state="inactive", Description="rescue shell"),
        u("unused-required.service", state="inactive"),
        u("wants-unused.service", state="inactive", Wants="unused-required.service",
          After="unused-required.service"),
        u("unused-files.service", state="inactive", files={
            "/etc/systemd/system/unused-files.service": "[Service]\nExecStart=/bin/true\n"
            "DBusName=org.example.File\n"}),
        u("unused-listen.socket", state="inactive", files={
            "/etc/systemd/system/unused-listen.socket": "[Socket]\nListenStream=/run/foo\n"}),
    ]
    capture = {
        "units": units,
        "enabled": ["steam.service", "used.service", "unused.socket", "unused-dbus.service",
                    "unused-timer.service", "unused-offline.service", "unused-recovery.service",
                    "unused-required.service", "unused-files.service", "unused-listen.socket",
                    "missing.service"],
        "sockets": [{"listen": "/run/x", "unit": "x.socket", "activates": "unused.socket"}],
        "timers": [{"unit": "unused-timer.timer", "activates": "unused-timer.service"}],
        "dbus_services": [{"name": "org.example.Bar", "systemd_service": "unused-dbus.service"}],
        "critical_chain_raw": "multi-user.target @5s",
    }
    rep = analysis.analyze_services(capture)
    assert rep["enabled_count"] == 11
    by = {x["unit"]: x for x in rep["enabled_not_started"]}
    assert "steam.service" not in by and "used.service" not in by
    assert "socket-activated" in by["unused.socket"]["flags"]
    assert "dbus-activated" in by["unused-dbus.service"]["flags"]
    assert "timer-activated" in by["unused-timer.service"]["flags"]
    assert "offline-sensitive" in by["unused-offline.service"]["flags"]
    assert "recovery-related" in by["unused-recovery.service"]["flags"]
    assert "wanted-by" in by["unused-required.service"]["flags"]
    assert any("wants-unused.service" in x for x in by["unused-required.service"]["details"]["wanted_by"])
    assert "ordered-after-by" in by["unused-required.service"]["details"]
    assert "dbus-activated" in by["unused-files.service"]["flags"]
    assert "socket-activated" in by["unused-listen.socket"]["flags"]
    assert by["missing.service"]["flags"] == ["not-loaded-or-not-captured"]
    assert [c["unit"] for c in rep["chains"]["multi-user.target"]] == ["multi-user.target"]
    steam_chain = [c["unit"] for c in rep["chains"]["steam.service"]]
    assert steam_chain[-1] == "steam.service" and "basic.target" in steam_chain
    assert rep["critical_chain_raw"] == "multi-user.target @5s"


def test_gpu_parse_and_compare():
    cold = """
timing: vkCreateInstance 1200 us
timing: vkCreateDevice 9000 us (create 8000 us, cache 500 us)
timing: pipeline cache load 0 KB in 10 us
timing: graphics pipeline #1 n=1 25000 us cache 64 KB
timing: graphics pipeline #2 n=2 30000 us cache 128 KB
timing: compute pipeline #1 n=1 15000 us
timing: pipeline cache write 128 KB in 2500 us
"""
    warm = """
timing: vkCreateInstance 1000 us
timing: vkCreateDevice 6000 us (create 5000 us, cache 900 us)
timing: pipeline cache load 128 KB in 800 us
timing: graphics pipeline #1 n=1 2000 us cache 128 KB
timing: compute pipeline #1 n=1 1000 us
timing: pipeline cache write 128 KB in 400 us
"""
    c = analysis.parse_gpu_log(cold)
    w = analysis.parse_gpu_log(warm)
    assert c["summary"]["instance_create_us"] == 1200
    assert c["summary"]["device_create_us"] == 9000
    assert c["summary"]["device_vkcreate_us"] == 8000 and c["summary"]["device_cache_us"] == 500
    assert c["summary"]["first_graphics_us"] == 25000
    assert c["summary"]["graphics_logged"] == 2 and c["summary"]["graphics_slow_count"] == 2
    assert c["summary"]["graphics_total_us"] == 55000 and c["summary"]["graphics_max_us"] == 30000
    assert c["summary"]["first_compute_us"] == 15000
    assert c["summary"]["cache_write_kb"] == 128 and c["summary"]["cache_write_us"] == 2500
    assert w["summary"]["cache_load_kb"] == 128 and w["summary"]["cache_load_us"] == 800
    comp = analysis.compare_gpu({"cold": c, "warm": w})
    row = next(r for r in comp["rows"] if r["field"] == "first_graphics_us")
    assert row["cold"] == 25000 and row["warm"] == 2000 and row["delta"] == -23000


def test_layer_sources_log_the_timing_lines_parsed():
    texts = {
        "quest1_compat_instance.c": "timing: vkCreateInstance %llu us",
        "quest1_compat_device.c": "timing: vkCreateDevice %llu us (create %llu us, cache %llu us)",
        "quest1_compat_pcache.c": "timing: pipeline cache load %zu KB in %llu us",
        "quest1_compat_pipelines.c": "timing: graphics pipeline #%u n=%u %llu us cache %zu KB",
    }
    base = Path(ROOT) / "src/vklayer-steamvr"
    for fname, needle in texts.items():
        assert needle in (base / fname).read_text(encoding="utf-8"), fname
    pc = (base / "quest1_compat_pcache.c").read_text(encoding="utf-8")
    assert "timing: pipeline cache write %zu KB in %llu us" in pc


def test_io_analysis_and_errors():
    lines = [
        {"kind": "start", "boot_id": "abc", "hz": 100.0, "interval": 0.25},
        {"kind": "sample", "t": 10.0, "procs": [
            {"pid": 100, "comm": "vrcompositor", "rchar": 500000, "read_bytes": 4096, "write_bytes": 0,
             "majflt": 3, "minflt": 10, "blkio_ticks": 50, "dstate": True},
            {"pid": 101, "comm": "steam", "rchar": 200000, "read_bytes": 2048, "write_bytes": 10,
             "majflt": 1, "minflt": 2, "blkio_ticks": 10, "dstate": False}],
         "disks": {"sda": {"read_sectors": 8, "write_sectors": 2, "io_ms": 12}}},
        {"kind": "files", "t": 10.0, "pid": 100, "comm": "vrcompositor",
         "new_maps": ["/opt/steamvr/bin/vrcompositor"], "new_fds": ["/home/steamos/foo.pcache"]},
        {"kind": "sample", "t": 10.25, "procs": [
            {"pid": 100, "comm": "vrcompositor", "rchar": 100000, "read_bytes": 8192, "write_bytes": 5,
             "majflt": 2, "minflt": 1, "blkio_ticks": 25, "dstate": False}],
         "disks": {"sda": {"read_sectors": 4, "write_sectors": 0, "io_ms": 8}}},
        {"kind": "files", "t": 10.25, "pid": 100, "comm": "vrcompositor",
         "new_maps": ["/opt/steamvr/bin/vrcompositor"], "new_fds": ["/dev/dri/renderD128"]},
        {"kind": "sample", "t": 30.0, "procs": [
            {"pid": 101, "comm": "steam", "rchar": 999999, "read_bytes": 0, "write_bytes": 0,
             "majflt": 0, "minflt": 0, "blkio_ticks": 0, "dstate": False}], "disks": {}},
    ]
    entries = analysis.parse_jsonl("\n".join(json.dumps(x) for x in lines))
    rep = analysis.analyze_io(entries)
    procs = {p["comm"]: p for p in rep["processes"]}
    assert rep["samples"] == 3 and rep["boot_id"] == "abc"
    assert procs["vrcompositor"]["rchar"] == 600000 and procs["vrcompositor"]["read_bytes"] == 12288
    assert procs["vrcompositor"]["majflt"] == 5
    assert procs["vrcompositor"]["blkio_ms"] == pytest.approx(750.0)
    assert procs["vrcompositor"]["dstate_samples"] == 1
    assert rep["disks"] == [{"dev": "sda", "read_bytes": 12 * 512, "write_bytes": 2 * 512, "io_ms": 20}]
    assert procs["vrcompositor"]["comm"] in rep["heavy_processes"]
    files = rep["files_by_heavy_process"]["vrcompositor"]
    assert [f["path"] for f in files] == ["/opt/steamvr/bin/vrcompositor", "/home/steamos/foo.pcache",
                                          "/dev/dri/renderD128"]
    early = analysis.analyze_io(entries, until=10.2)
    assert early["samples"] == 1
    with pytest.raises(ValueError):
        analysis.parse_jsonl("{bad json}\n")


def test_memory_analysis_pressure_and_service_overlap():
    unit = {"Id": "steam.service", "ActiveState": "active", "SubState": "running",
            "ExecMainStartTimestampMonotonic": str(int(10.2 * 1e6))}
    entries = [
        {"kind": "start", "boot_id": "m1", "interval": 0.25},
        {"kind": "sample", "t": 10.0,
         "meminfo": {"MemAvailable": 600000, "SwapTotal": 7000000, "SwapFree": 7000000},
         "vmstat": {k: 0 for k in ("pgmajfault", "pswpin", "pswpout", "allocstall", "compact_stall",
                                    "pgscan_direct", "pgsteal_direct", "pgscan_kswapd", "pgsteal_kswapd")},
         "zram": {"orig_data_size": 1000, "compr_data_size": 500, "mem_used_total": 1000},
         "disks": {"sda": {"read_sectors": 10, "write_sectors": 0, "io_ms": 5}}},
        {"kind": "sample", "t": 10.25,
         "meminfo": {"MemAvailable": 120000, "SwapTotal": 7000000, "SwapFree": 6900000},
         "vmstat": {"pgmajfault": 40, "pswpin": 5, "pswpout": 10, "allocstall": 3, "compact_stall": 1,
                    "pgscan_direct": 100, "pgsteal_direct": 90, "pgscan_kswapd": 20, "pgsteal_kswapd": 18},
         "zram": {"orig_data_size": 4000, "compr_data_size": 1000, "mem_used_total": 2000,
                  "pages_compacted": 2},
         "disks": {"zram0": {"read_sectors": 2, "write_sectors": 4, "io_ms": 1}}},
        {"kind": "sample", "t": 10.5,
         "meminfo": {"MemAvailable": 300000, "SwapTotal": 7000000, "SwapFree": 5000000},
         "vmstat": {"pgmajfault": 5, "pswpin": 0, "pswpout": 0, "allocstall": 0, "compact_stall": 0,
                    "pgscan_direct": 0, "pgsteal_direct": 0, "pgscan_kswapd": 0, "pgsteal_kswapd": 0},
         "zram": {"orig_data_size": 4000, "compr_data_size": 2000, "mem_used_total": 3000},
         "disks": {}},
    ]
    rep = analysis.analyze_memory(entries, low_mb=250, services={"units": [unit]})
    assert rep["samples"] == 3 and rep["boot_id"] == "m1"
    assert rep["mem_available_kb"]["start"] == 600000 and rep["mem_available_kb"]["end"] == 300000
    assert rep["mem_available_kb"]["min"] == 120000 and rep["mem_available_kb"]["min_t_s"] == 10.25
    assert len(rep["low_intervals"]) == 1
    assert rep["low_intervals"][0]["start_s"] == 10.25 and rep["low_intervals"][0]["end_s"] == 10.25
    assert rep["vmstat_totals"]["pgmajfault"] == 45 and rep["vmstat_totals"]["allocstall"] == 3
    assert rep["vmstat_totals"]["pswpin"] == 5 and rep["vmstat_totals"]["pswpout"] == 10
    assert rep["swap_io_pages"] == 15 and rep["swap_io_kb"] == 60
    assert rep["swap_used_kb"]["max"] == 2000000
    assert rep["peak_interval"]["allocstall"] == {"value": 3, "t_s": 10.25}
    assert len(rep["pressure_events"]) == 1
    ev = rep["pressure_events"][0]
    assert ev["t_s"] == 10.25 and ev["units"] == ["steam.service"]
    assert ev["mem_available_kb"] == 120000
    assert rep["zram"]["orig_start_kb"] == round(1000 / 1024.0, 1)
    assert rep["zram"]["compression_ratio"] == 2.0
    assert rep["zram"]["peak_mem_used_kb"] == round(3000 / 1024.0, 1)
    overlaps = rep["unit_overlaps"]
    assert len(overlaps) == 1 and overlaps[0]["units"] == ["steam.service"]
    assert overlaps[0]["allocstall"] == 3 and overlaps[0]["pswpin"] == 5
    disks = {d["dev"]: d for d in rep["disks"]}
    assert disks["sda"]["read_bytes"] == 10 * 512 and disks["zram0"]["write_bytes"] == 4 * 512


def test_cli_commands(tmp_path):
    visual = tmp_path / "boot.txt"
    visual.write_text("[ 3.385000] q1logo: logo on the panels\n"
                      "[ 10.500000] q1splash: first animated frame on the panels\n")
    cap = tmp_path / "services.json"
    cap.write_text(json.dumps({"units": [], "enabled": []}))
    io = tmp_path / "io.jsonl"
    io.write_text(json.dumps({"kind": "start", "hz": 100}) + "\n" +
                  json.dumps({"kind": "sample", "t": 1.0, "procs": [], "disks": {}}) + "\n")
    mem = tmp_path / "mem.jsonl"
    mem.write_text(json.dumps({"kind": "start", "interval": 0.25}) + "\n" +
                   json.dumps({"kind": "sample", "t": 1.0, "meminfo": {"MemAvailable": 300000},
                               "vmstat": {}}) + "\n")
    gpu = tmp_path / "gpu.log"
    gpu.write_text("timing: vkCreateInstance 500 us\n")
    cases = [
        ("initramfs", str(visual), "--json"),
        ("visual", str(visual), "--json"),
        ("services", str(cap), "--json"),
        ("gpu", str(gpu), "--json"),
        ("io", str(io), "--json"),
        ("mem", str(mem), "--json"),
    ]
    for cmd in cases:
        r = subprocess.run([sys.executable, str(TOOLS / "boot-investigate.py"), *cmd],
                           capture_output=True, text=True, timeout=30)
        assert r.returncode == 0, (cmd, r.stderr)
        json.loads(r.stdout)
    # human formats do not crash either
    for cmd in [("visual", str(visual)), ("gpu", str(gpu)), ("io", str(io)), ("mem", str(mem)),
                ("services", str(cap))]:
        r = subprocess.run([sys.executable, str(TOOLS / "boot-investigate.py"), *cmd],
                           capture_output=True, text=True, timeout=30)
        assert r.returncode == 0, (cmd, r.stderr)
    r = subprocess.run([sys.executable, str(TOOLS / "boot-investigate.py"), "io", str(tmp_path / "missing")],
                       capture_output=True, text=True, timeout=30)
    assert r.returncode == 2 and "boot-investigate:" in r.stderr


def test_headset_scripts_parse_and_run_help():
    for script in SCRIPTS:
        r = subprocess.run([sys.executable, "-m", "py_compile", str(script)], capture_output=True, text=True)
        assert r.returncode == 0, r.stderr
        r = subprocess.run([sys.executable, str(script), "--help"], capture_output=True, text=True, timeout=30)
        assert r.returncode == 0, r.stderr
    capture = (TOOLS / "headset-dev/boot-capture.py").read_text(encoding="utf-8")
    # templates need an instance and -.mount starts with a dash: both made systemctl show abort a whole batch
    assert '"@" not in' in capture
    assert 'args + ["--"] + names' in capture


@pytest.mark.skipif(not Path("/proc/self/stat").exists(), reason="needs /proc")
def test_samplers_produce_analyzable_jsonl(tmp_path):
    io_out = tmp_path / "io.jsonl"
    mem_out = tmp_path / "mem.jsonl"
    for script, out in (("boot-io.py", io_out), ("boot-mem.py", mem_out)):
        r = subprocess.run([sys.executable, str(TOOLS / "headset-dev" / script),
                            "--seconds", "0.35", "--interval", "0.1", "--out", str(out)],
                           capture_output=True, text=True, timeout=30)
        assert r.returncode == 0, r.stderr
        entries = analysis.parse_jsonl(out.read_text())
        assert entries[0]["kind"] == "start"
        assert any(e.get("kind") == "sample" for e in entries)
    io_rep = analysis.analyze_io(analysis.parse_jsonl(io_out.read_text()))
    assert io_rep["samples"] >= 1
    mem_rep = analysis.analyze_memory(analysis.parse_jsonl(mem_out.read_text()))
    assert mem_rep["samples"] >= 1
    assert mem_rep["mem_available_kb"]["min"] is not None


@pytest.mark.skipif(sys.platform == "win32", reason="initramfs shell")
def test_last_marker_reads_moved_proc(tmp_path):
    init = (Path(ROOT) / "initrd/init").read_text(encoding="utf-8")
    code = init[init.index("log() {"):init.index('log "mode=')]
    last = next(line.strip() for line in init.splitlines() if "phase switch-root" in line)
    (tmp_path / "proc").mkdir()
    (tmp_path / "proc/uptime").write_text("3.12 8.00\n", encoding="utf-8")
    out = subprocess.check_output(["sh", "-c", code + last.replace("/newroot", ".")],
                                  cwd=tmp_path, text=True, timeout=3)
    assert out.strip() == "holo-init: phase=switch-root t=3.12"


@pytest.mark.skipif(sys.platform == "win32", reason="initramfs shell")
def test_handoff_drain_waits_for_live_processes(tmp_path):
    # The handoff polls /proc until only PID 1 is left instead of a fixed sleep. Against a fake
    # proc tree (sleep stubbed so the bounded case costs no time): PID 1 alone and a zombie read
    # as gone; a live process (exe symlink) keeps it waiting up to its bound.
    sh = shutil.which("sh")
    if not sh:
        pytest.skip("no POSIX sh on this host")
    init = (Path(ROOT) / "initrd/init").read_text(encoding="utf-8")
    assert "\ndrain() {" in init
    fn = "drain() {" + init.split("\ndrain() {", 1)[1].split("\n}\n", 1)[0] + "\n}\n"
    stub = tmp_path / "sleep"
    stub.write_text("#!/bin/sh\nexit 0\n", encoding="utf-8")
    stub.chmod(0o755)

    def drain(proc):
        return subprocess.run([sh, "-c", 'PATH=%s:/usr/bin:/bin\n%s\ndrain "%s"' % (tmp_path, fn, proc)],
                              capture_output=True, text=True, timeout=30)

    def proc_dir(name, live, zombie):
        d = tmp_path / name
        d.mkdir()
        (d / "1").mkdir()
        os.symlink("/bin/sh", str(d / "1" / "exe"))
        if live:
            (d / "42").mkdir()
            os.symlink("/bin/sh", str(d / "42" / "exe"))
        if zombie:
            (d / "7").mkdir()
            os.symlink("/nowhere/at/all", str(d / "7" / "exe"))  # (there, but it cannot be read: as a kernel thread's)
        return d

    assert drain(proc_dir("proc-pid1", False, False)).returncode == 0
    assert drain(proc_dir("proc-zombie", False, True)).returncode == 0
    assert drain(proc_dir("proc-live", True, False)).returncode == 1
