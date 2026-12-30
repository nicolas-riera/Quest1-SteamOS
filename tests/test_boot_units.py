"""Boot path ordering and script checks (device/*.sh), run without a headset.

2026-12-18 boot trace: android-modem took 6.5 s (6 s of fixed sleeps), holo-audio 3.3 s, the splash movie
5.4 s; the modem split lets holo-audio, tracking, NetworkManager and Steam start ~5 s earlier, and the
Wi-Fi stage only gates NetworkManager, not audio/tracking. These tests pin those unit dependencies and
the modem script's staged, polled bring-up. What only the headset can confirm is the real timings and that
the daemons register before their consumers ask (docs/performance.md, 2026-12-18).
"""
import io
import os
import re
import shutil
import subprocess
import sys
import time
import types
from pathlib import Path

import pytest

from conftest import ROOT

DEVICE = Path(ROOT) / "device"
MODEM = DEVICE / "holo-android-modem.sh"
WIFI = DEVICE / "holo-wifi.sh"
STEAM = DEVICE / "holo-steam-session.sh"
TRACKING = DEVICE / "holo-android-tracking.sh"
AUDIO = DEVICE / "holo-audio.sh"
MONADO = DEVICE / "holo-monado.sh"


def read(path):
    return path.read_text(encoding="utf-8")


def heredoc(text, marker):
    """The body of the here-document starting after `<<'<marker>'` up to a line with <marker>."""
    out = []
    for block in re.findall(r"<<'" + re.escape(marker) + r"'\n(.*?)\n" + re.escape(marker) + r"\n", text, re.S):
        out.append(block)
    return out


def unit_block(text, unit_name):
    """The [Unit]/[Service] heredoc written to /etc/systemd/system/<unit_name> (marker EOF or EOF2)."""
    m = re.search(
        r"cat > [^\n]*" + re.escape(unit_name) + r"[^\n]*<<'([^']+)'\n(.*?)\n\1\n", text, re.S)
    assert m, "no heredoc for %s" % unit_name
    return m.group(2)


def shell_func(text, name):
    """The shell function `name() { ... }`, up to its closing brace at the start of a line."""
    assert "\n%s() {" % name in text, "no shell function %s" % name
    return name + "() {" + text.split("\n%s() {" % name, 1)[1].split("\n}\n", 1)[0] + "\n}\n"


def sh_or_skip():
    sh = shutil.which("sh")
    if not sh or sys.platform == "win32":
        pytest.skip("no POSIX sh on this PC")
    return sh


def test_scripts_parse():
    sh = sh_or_skip()
    for path in (MODEM, WIFI, STEAM, TRACKING, AUDIO):
        r = subprocess.run([sh, "-n", str(path)], capture_output=True, text=True, timeout=30)
        assert r.returncode == 0, "%s: %s" % (path.name, r.stderr)


def test_modem_split_in_four_stages():
    text = read(MODEM)
    for fn in ("prep", "rpc", "core", "wifi", "start", "stop"):
        assert "\n%s() {" % fn in text, "missing %s()" % fn
    start = shell_func(text, "start")
    assert re.search(r"prep\s*\n\s*rpc\s*\n\s*core\s*\n\s*wifi", start), start

    # No fixed multi-second waits left (the old 2+1+1+2 s). The only numeric sleeps are short registration pauses.
    sleeps = [float(v) for v in re.findall(r"\bsleep\s+([0-9]+(?:\.[0-9]+)?)", text)]
    assert sleeps and max(sleeps) <= 0.5, sleeps

    # Wait by exact process comm only (never -f: it could match the caller's ssh command line). The poll reads
    # /proc/<pid>/comm itself: spawning pgrep per poll cost ~1.5 s of the rpc stage at boot (2026-12-18).
    wait = shell_func(text, "wait_proc")
    assert "/proc/[0-9]*/comm" in wait
    assert "pgrep" not in wait
    assert not re.search(r"pgrep\s+-[a-zA-Z]*f", text)
    assert not re.search(r"pkill\s+-[a-zA-Z]*f", text)

    # The ADSP (holo-audio) waits for remote storage, not binder or Wi-Fi.
    rpc = shell_func(text, "rpc")
    core = shell_func(text, "core")
    wifi = shell_func(text, "wifi")
    launches = ("$V/qrtr-ns", "$V/pd-mapper", "/system/bin/servicemanager", "$V/vndservicemanager")
    for daemon in launches:
        assert daemon in (rpc if daemon in launches[:2] else core)
        assert daemon not in wifi, "wifi() must not start %s" % daemon
    assert "for d in rmt_storage tftp_server" in rpc
    assert "rmt_storage" not in wifi and "tftp_server" not in wifi
    assert "$V/cnss-daemon" in wifi and "boot_wlan" in wifi
    # nothing answers for Android's peripheral manager here but the preload, which must be left out when it is missing
    # (bionic's linker refuses to start a program without its preload)
    assert '[ -s $P ] && P="LD_PRELOAD=$P" || P=' in wifi and "setsid $E $P " in wifi
    assert "$V/cnss-daemon" not in core and "boot_wlan" not in core
    # QRTR namespace before pd-mapper, pd-mapper before the remote file system / binder users rely on it.
    assert rpc.index("$V/qrtr-ns") < rpc.index("$V/pd-mapper") < rpc.index("for d in rmt_storage")
    # Wi-Fi requires the core marker; core requires the prep marker.
    assert "$L/started" in wifi
    assert "$L/prep" in shell_func(text, "prep")


def test_modem_install_writes_four_ordered_units():
    text = read(MODEM)
    prep = unit_block(text, "android-modem-prep.service")
    rpc = unit_block(text, "android-modem-rpc.service")
    core = unit_block(text, "android-modem.service")
    wifi = unit_block(text, "android-modem-wifi.service")
    assert "ExecStart=/usr/local/sbin/holo-android-modem prep" in prep
    assert "ExecStart=/usr/local/sbin/holo-android-modem core" in core
    assert "ExecStart=/usr/local/sbin/holo-android-modem wifi" in wifi
    assert "Requires=android-modem-prep.service" in rpc and "After=android-modem-prep.service" in rpc
    assert "Requires=android-modem-rpc.service" in core and "After=android-modem-rpc.service" in core
    assert "ExecStart=/usr/local/sbin/holo-android-modem rpc" in rpc
    assert "Requires=android-modem.service" in wifi and "After=android-modem.service" in wifi
    assert "Requires=holo-android-blobs.service" in prep and "After=holo-android-blobs.service" in prep
    enable = re.search(r"systemctl enable[^\n]*", text).group(0)
    for unit in ("android-modem-prep.service", "android-modem-rpc.service", "android-modem.service", "android-modem-wifi.service"):
        assert unit in enable, enable
    # Never stop the modem from Linux (AGENTS.md safety rule): stop() only reports it stays up.
    stop = shell_func(text, "stop")
    assert "left running until reboot" in stop
    commands = "\n".join(l for l in stop.splitlines() if not l.lstrip().startswith("#"))
    assert not re.search(r"\b(kill|pkill|systemctl)\b", commands), commands
    assert not re.search(r"^\s*reboot\b", commands, re.M), commands


def test_wait_proc_polls_by_name_and_is_bounded(tmp_path):
    sh = sh_or_skip()
    if not Path("/proc").is_dir():
        pytest.skip("no /proc on this host")
    text = read(MODEM)
    fn = shell_func(text, "wait_proc")
    # A real process whose comm is a unique name: wait_proc must find it through /proc/<pid>/comm.
    name = "q1wait%d" % (os.getpid() % 100000)
    exe = tmp_path / name
    shutil.copy("/bin/sleep", exe)
    exe.chmod(0o755)
    proc = subprocess.Popen([str(exe), "30"])
    try:
        script = f"PATH=/usr/bin:/bin\n{fn}\nwait_proc {name}\n"
        r = subprocess.run([sh, "-c", script], capture_output=True, text=True, timeout=30)
        assert r.returncode == 0, r.stdout + r.stderr

        # An unknown name -> 60 poll steps (59 sleeps) and failure; sleep is stubbed so this takes no time.
        sleeps = tmp_path / "sleeps"
        (tmp_path / "sleep").write_text("#!/bin/sh\necho \"$*\" >> %s\n" % sleeps, encoding="utf-8")
        (tmp_path / "sleep").chmod(0o755)
        script2 = f"PATH={tmp_path}:/usr/bin:/bin\n{fn}\nwait_proc no-such-process-q1\n"
        r = subprocess.run([sh, "-c", script2], capture_output=True, text=True, timeout=30)
        assert r.returncode == 1, r.stdout + r.stderr
        assert sleeps.read_text().splitlines() == ["0.05"] * 59
    finally:
        proc.terminate()
        proc.wait(timeout=10)


def test_tracking_v72_dropin_reloads_only_when_changed(tmp_path):
    text = read(TRACKING)
    # The drop-in is decided at every boot from v72_on(), before trackingservice. A reload happens only when the file
    # changed: daemon-reload blocks PID 1 for ~1.3 s at boot (2026-12-18). It must therefore outlive a shutdown: in /run
    # it changed at every boot (2026-12-22).
    assert "v72_dropin   # the binds that go with the property just written" in text
    assert text.index("mv -f $R/__properties__.new $R/__properties__") < text.index("v72_dropin   #")
    fn = shell_func(text, "v72_dropin")
    assert 'cmp -s $D.new $D' in fn.split('systemctl daemon-reload', 1)[0]
    assert '[ "$changed" = 1 ] && systemctl daemon-reload' in fn
    assert fn.count("systemctl daemon-reload") == 1
    install = shell_func(text, "install_units")
    assert "hands-v72.conf" not in install and "if v72_on" not in install
    assert "/run/systemd" not in fn

    sh = sh_or_skip()
    # Run the real function with its absolute paths redirected; v72_on and systemctl are stubbed.
    body = (fn.replace("/etc/systemd/system", str(tmp_path / "etc-sd"))
              .replace("/data/quest1", str(tmp_path / "data-quest1"))
              .replace("/android/system/etc/handtracking/runtime/quest", str(tmp_path / "q"))
              .replace("/system/etc/handtracking/runtime/hollywood", str(tmp_path / "h")))
    reloads = tmp_path / "reloads"
    prelude = f"""PATH=/usr/bin:/bin
V72={tmp_path}/v72
v72_on() {{ [ -e {tmp_path}/on ]; }}
systemctl() {{ echo "$*" >> {reloads}; }}
"""
    run = lambda: subprocess.run([sh, "-c", prelude + body + "\nv72_dropin\n"], capture_output=True,
                                 text=True, timeout=30)

    conf = tmp_path / "etc-sd" / "android-trackingservice.service.d" / "hands-v72.conf"

    def boot(reloaded):
        reloads.unlink(missing_ok=True)
        r = run()
        assert r.returncode == 0, r.stdout + r.stderr
        assert (reloads.read_text().splitlines() if reloads.exists() else []) == ["daemon-reload"] * reloaded
        assert not (conf.parent / "hands-v72.conf.new").exists()

    boot(0)  # no v72 engine, no old copy: nothing changed
    conf.parent.mkdir(parents=True)
    conf.write_text("[Service]\n")
    boot(1)  # an old copy goes
    assert not conf.exists()
    (tmp_path / "on").write_text("")
    boot(1)
    assert "BindReadOnlyPaths=/usr/local/lib/q1track/q1engines.so:/system/lib64/libtrackingengines.so" in conf.read_text()
    boot(0)  # every boot after that
    conf.write_text("")  # damaged, or another version's
    boot(1)
    boot(0)


def test_audio_static_mixer_batched_into_one_amixer():
    start = shell_func(read(AUDIO), "start")
    # One amixer process for all static controls (25 separate forks took ~1 s at boot, 2026-12-18).
    assert start.count("| amixer -q -c \"$c\" -s") == 1
    assert "amixer -q -c \"$c\" cset" not in start
    assert "a() {" not in start
    for cset in ("PRIM_MI2S_RX Format' S24_3LE", "PRIM_MI2S_TX Channels' Two", "EQ Pre Gain' 10",
                 "MIC Volume' 11,11", "EQ Band $b' $g"):
        assert cset in start


def test_udev_v4l_rule_skips_v4l_id_but_keeps_by_path():
    text = read(STEAM)
    m = re.search(r"cat > /etc/udev/rules\.d/60-persistent-v4l\.rules <<'EOF'\n(.*?)\nEOF\n", text, re.S)
    assert m, "no 60-persistent-v4l.rules heredoc"
    rule = m.group(1)
    assert 'KERNEL=="video32|video33", GOTO="persistent_v4l_end"' in rule
    assert 'KERNEL=="video*", GOTO="persistent_v4l_no_id"' in rule
    assert rule.index('KERNEL=="video*", GOTO="persistent_v4l_no_id"') < rule.index('IMPORT{program}="v4l_id $devnode"')
    assert rule.index('IMPORT{program}="v4l_id $devnode"') < rule.index('LABEL="persistent_v4l_no_id"')
    assert rule.index('LABEL="persistent_v4l_no_id"') < rule.index('IMPORT{builtin}="path_id"')
    assert 'SYMLINK+="v4l/by-path/$env{ID_PATH}-video-index$attr{index}"' in rule
    assert 'LABEL="persistent_v4l_end"' in rule


def test_network_manager_waits_for_wifi_stage_not_core():
    text = read(WIFI)
    dropin = unit_block(text, "NetworkManager.service.d/quest1-after-modem.conf")
    # NetworkManager must wait until wlan0 exists (Wi-Fi firmware), not merely for the modem core.
    assert "After=android-modem-wifi.service" in dropin
    assert "Wants=android-modem-wifi.service" in dropin
    assert not re.search(r"After=android-modem\.service\b", dropin)


def test_gpu_access_before_udev_coldplug():
    text = read(STEAM)
    early = unit_block(text, "/etc/tmpfiles.d/quest1-gpu.conf")
    later = unit_block(text, "/etc/udev/rules.d/70-quest1-gpu.rules")
    # Only fix up existing device nodes. Later uevents must grant the same access.
    devices = ("ion", "kgsl-3d0")
    assert sorted(line.split() for line in early.splitlines()) == [
        ["z", "/dev/" + name, "0660", "root", "render", "-"] for name in devices
    ]
    for name in devices:
        assert f'KERNEL=="{name}", GROUP="render", MODE="0660"' in later


def test_steam_retries_once_quickly_then_backs_off():
    lines = unit_block(read(STEAM), "steam.service").splitlines()
    for setting in ("Restart=always", "RestartSec=1s", "RestartSteps=1", "RestartMaxDelaySec=5s"):
        assert setting in lines


def test_steam_shares_android_gpu_partitions_with_proton():
    steam = unit_block(read(STEAM), "steam.service")
    assert "Environment=PRESSURE_VESSEL_FILESYSTEMS_RO=/system:/vendor:/apex" in steam
    assert "quest1-sarek-tool" in steam
    assert "quest1-bind-sarek" not in steam
    assert "mount --bind" not in steam


def test_steam_does_not_wait_for_network_online():
    text = read(STEAM)
    steam = unit_block(text, "steam.service")
    after = [l for l in steam.splitlines() if l.startswith("After=")]
    assert after, steam
    assert not any("network-online.target" in l for l in after), after
    joined = "\n".join(after)
    assert "xvfb.service" in joined and "user@1000.service" in joined
    assert "Wants=user@1000.service" in steam


def test_tracking_setup_uses_prep_and_tracking_boot_keeps_core_binder():
    text = read(TRACKING)
    setup = unit_block(text, "android-tracking-setup.service")
    assert "android-modem-prep.service" in setup
    assert not re.search(r"android-modem\.service\b", setup), setup
    # The Meta stack still needs the binder managers from the core stage.
    boot = unit_block(text, "android-tracking-boot.service")
    after = [l for l in boot.splitlines() if l.startswith("After=")][0]
    assert "android-modem-prep.service" in after and "android-modem.service" not in after
    assert "Wants=android-modem.service" in boot
    assert "After=android-tracking-setup.service android-hwservicemanager.service android-modem.service" in text
    assert "meta_start || true" not in text
    assert "android-modem-wifi" not in after


def test_audio_waits_for_rpc_not_binder_or_wifi():
    text = read(AUDIO)
    unit = unit_block(text, "holo-audio.service")
    after = [l for l in unit.splitlines() if l.startswith("After=")][0]
    assert "android-modem-rpc.service" in after
    assert "android-modem.service" not in after
    assert "android-modem-wifi.service" not in after
    # Steam waits for holo-audio: the sound card's first setup restarts a running PipeWire, and Steam's web
    # helper never reconnects its audio after that (docs/audio.md, 2026-12-16). Not for the network.
    steam_after = unit_block(read(STEAM), "steam.service").split("After=", 1)[1].splitlines()[0]
    assert "holo-audio.service" in steam_after
    assert "network" not in steam_after


def test_boot_probe_defers_only_legacy_work():
    patch = read(Path(ROOT) / "kernel/smb2-defer-legacy.patch")
    assert "kernel/smb2-defer-legacy.patch" in read(Path(ROOT) / "tools/build-boot.sh")
    assert patch.index("device_init_wakeup") < patch.index("+\t\tschedule_work") < patch.index("QPNP SMB2 probed")
    assert "chg->boot_legacy_pending = true;" in patch
    assert patch.index("smblib_usb_typec_change(chg)") < patch.index("chg->boot_legacy_pending = false;")
    assert not re.search(r"^-[^-].*(msleep|mutex_|cancel_work)", patch, re.M)


def test_gpu_page_pools_hold_only_what_buffers_take():
    """The GPU driver's pools of 64 KB and 1 MB pages held 48 MB since the boot that nothing gave back: they have no
    qcom,mempool-allocate, so the shrinker skips them, and almost no buffer asks for such pages (2026-12-22)."""
    build = read(Path(ROOT) / "tools/build-boot.sh")
    assert "kernel apply \"$P/kernel/kgsl-pools.patch\"" in build
    patch = read(Path(ROOT) / "kernel/kgsl-pools.patch")
    assert re.findall(r"^-\s+qcom,mempool-page-size\s+= <(\d+)>", patch, re.M) == ["1048576"]
    # 64 KB pages only when a buffer asks for them, and given back
    assert re.search(r"^\+\s+qcom,mempool-reserved = <0>;\n\+\s+qcom,mempool-allocate;", patch, re.M)
    cap = int(re.search(r"^\+\s+qcom,mempool-max-pages = <(\d+)>", patch, re.M)[1])
    # in 4 KB pages, and above the 16 MB the two pools left set aside at boot (2048 of 4 KB, 1024 of 8 KB)
    assert 2048 + 2 * 1024 < cap <= 32 * 256


def test_realtime_threads_reclaim_last():
    """Monado's vsync thread was made to reclaim memory itself, inside a 40-byte send() or the display's commit: the
    panels held a picture for up to 1.8 s (2026-12-22)."""
    assert "kernel apply \"$P/kernel/rt-reserve.patch\"" in read(Path(ROOT) / "tools/build-boot.sh")
    patch = read(Path(ROOT) / "kernel/rt-reserve.patch")
    assert re.search(r"rt_task\(current\).*?^-\s+alloc_flags \|= ALLOC_HARDER;.*?^\+\s+alloc_flags \|= "
                     r"ALLOC_HARDER \| ALLOC_HIGH;", patch, re.M | re.S)


def test_a_thread_others_wait_for_frees_no_memory_first():
    """SteamVR's render thread and the tracking's stood still for up to 708 ms behind a thread of their own process that held
    mmap_sem in a page fault while it freed memory: every cgroup walked for one page, the ext4 journal waited for
    (2026-12-22)."""
    build = read(Path(ROOT) / "tools/build-boot.sh")
    order = [build.index('kernel apply "$P/kernel/%s.patch"' % n) for n in ("rt-reserve", "reclaim-latency", "ext4-evict-nowait")]
    assert order == sorted(order)  # the second is made on top of the first
    patch = read(Path(ROOT) / "kernel/reclaim-latency.patch")
    assert re.search(r"^-\s+if \(!global_reclaim\(sc\) &&\n\+\s+if \(!current_is_kswapd\(\) &&$", patch, re.M)
    assert re.search(r"^\+\s+rwsem_is_contended\(&current->mm->mmap_sem\)\)$.*?^\+\s+alloc_flags \|= ALLOC_HIGH;$", patch, re.M | re.S)
    assert re.search(r"^\+\s+inode->i_data\.nrpages\) \{$", read(Path(ROOT) / "kernel/ext4-evict-nowait.patch"), re.M)
    # the root, and the userdata it is in: a file's date is no reason to wait for the journal either
    mounts = re.findall(r"mount -t ext4 -o (rw\S*) \$(?:UD|LOOP) ", read(Path(ROOT) / "initrd/init"))
    assert len(mounts) == 2 and all("lazytime" in m.split(",") for m in mounts)


def test_a_folder_of_thousands_of_files_is_read_quickly():
    """Steam reads the whole folder before each file it makes: 12,800 pictures took Terraria minutes, ext4 hashing and sorting every name each time
    (issue #302). A block's order is kept with a copy of the block, and used only while both are the same: tools/vm/readdir.sh tries it."""
    build = read(Path(ROOT) / "tools/build-boot.sh")
    assert build.index('apply "$P/kernel/sec-$s.patch"') < build.index('apply "$P/kernel/ext4-readdir-order.patch"')
    patch = read(Path(ROOT) / "kernel/ext4-readdir-order.patch")
    assert re.search(r"^\+\s+memcmp\(leaf->data, bh->b_data, dir->i_sb->s_blocksize\)\) \{$", patch, re.M)
    assert '"$HERE/readdir.sh"' in read(Path(ROOT) / "tools/vm/scenarios.sh")


def test_swap_compresses_a_page_with_tables_for_a_page():
    """zstd was set up for data of unknown size: 768 KB of tables, 260 us of a small core for each page swapped out instead of
    110, next to the tracking (2026-12-22)."""
    assert 'kernel apply "$P/kernel/zstd-page-params.patch"' in read(Path(ROOT) / "tools/build-boot.sh")
    patch = read(Path(ROOT) / "kernel/zstd-page-params.patch")
    assert re.search(r"^-\treturn ZSTD_getParams\(ZSTD_DEF_LEVEL, 0, 0\);$", patch, re.M)
    assert re.search(r"^\+\treturn ZSTD_getParams\(ZSTD_DEF_LEVEL, PAGE_SIZE, 0\);$", patch, re.M)


def test_swappiness_counts_for_every_cgroup():
    """systemd makes system.slice and user.slice 0.14 s before it sets the sysctls, and each cgroup kept the value of its
    parent from when it was made: Steam, SteamVR and Chromium ran with 60 while vm.swappiness said 100 (2026-12-22)."""
    assert 'kernel apply "$P/kernel/swappiness-cgroup2.patch"' in read(Path(ROOT) / "tools/build-boot.sh")
    patch = read(Path(ROOT) / "kernel/swappiness-cgroup2.patch")
    assert re.search(r"^\+\tif \(cgroup_subsys_on_dfl\(memory_cgrp_subsys\)\)\n\+\t\treturn vm_swappiness;$", patch, re.M)
    limit = int(re.search(r"^\+static int two_hundred = (\d+);$", patch, re.M)[1])
    assert re.search(r"^\+\t\t\.extra2\t\t= &two_hundred,$", patch, re.M)
    value = int(re.search(r"^vm\.swappiness=(\d+)$", read(Path(ROOT) / "device/holo-perf.sh"), re.M)[1])
    assert 100 < value <= limit


def test_first_start_does_not_begin_in_the_past():
    """A fresh install started on the day systemd was built: no secure connection for ~30 s after the Wi-Fi (2026-12-22)."""
    assert re.search(r"^touch /usr/lib/clock-epoch$", read(DEVICE / "install-image.sh"), re.M)


def test_the_first_start_does_not_compile_the_hardware_database_again():
    # systemd-hwdb-update.service runs when /etc/udev/hwdb.bin is there and /etc was never updated: 14 s of a first start (2026-12-23)
    assert re.search(r"^rm -f /etc/udev/hwdb\.bin$", read(DEVICE / "install-image.sh"), re.M)


def test_kernel_keeps_tracing_and_function_symbols():
    options = {}
    for path in ("recon/kernel.config", "kernel/steamos.config"):
        for line in read(Path(ROOT) / path).splitlines():
            m = re.match(r"(?:# )?CONFIG_(\w+)(?:=(\w+)| is not set)$", line)
            if m:
                options[m[1]] = m[2] or "n"
    assert options["KALLSYMS_ALL"] == "n"
    for name in ("KALLSYMS", "FTRACE", "DEBUG_FS", "DM_VERITY_FEC"):
        assert options[name] == "y"


def test_steam_user_lingers_without_an_interactive_session(tmp_path):
    # The image is set up offline, with no running logind. Exercise the marker
    # creation against an empty root and again as on an update.
    setup = read(STEAM).split("cat > /etc/systemd/system/steam.service ", 1)[0]
    path = "/var/lib/systemd/linger"
    lines = [line.replace(path, "./linger") for line in setup.splitlines()
             if line.startswith(("mkdir ", "touch ")) and path in line]
    for _ in range(2):
        subprocess.run([sh_or_skip(), "-ec", "\n".join(lines)], cwd=tmp_path, check=True, timeout=5)
        assert (tmp_path / "linger/steamos").is_file()
        assert sorted(p.name for p in (tmp_path / "linger").iterdir()) == ["steamos"]


def test_session_generator_keeps_unrelated_ordering(tmp_path):
    script = unit_block(read(STEAM), "system-generators/q1-user-sessions")
    vendor = tmp_path / "vendor"
    vendor.mkdir()
    name = "systemd-user-sessions.service"
    source = "[Unit]\nAfter=home.mount network.target nss-user-lookup.target\nAfter=network.target remote-fs.target\nWants=network.target\n"
    (vendor / name).write_text(source)
    subprocess.run([sh_or_skip(), "-c", script.replace("/usr/lib/systemd/system", str(vendor)),
                    "generator", str(tmp_path)], check=True)
    assert (tmp_path / name).read_text() == source.replace("network.target ", "")


def test_tracking_one_blocking_transaction():
    text = read(TRACKING)
    script = shell_func(text, "meta_start")
    assert script.count("systemctl start") == 1 and "--no-block" not in script
    for unit in ("$BASE", "android-sensors-hal", "android-q1trackd", "android-trackingservice",
                 "android-cameramuxmode", "android-calibration", "android-q1handsd", "android-q1anchord"):
        assert unit in script
    assert "After=android-sensors-hal.service" in text
    assert re.search(r"After=android-runtimeipcbroker.service .*android-adsprpcd.service", text)


def test_splash_order_and_handoff():
    shell = read(DEVICE / "holo-bootsplash.sh")
    unit = unit_block(shell, "quest1-bootsplash.service")
    assert "After=android-gralloc.service\n" in unit
    assert "Before=monado.service" in unit
    # real time, so that the rest of the boot does not delay frames or sound; above q1-hangwatch (FIFO 1)
    assert "CPUSchedulingPolicy=fifo\n" in unit and "CPUSchedulingPriority=2\n" in unit
    player = unit_block(shell, "q1splash-play")
    assert "pulsesink" in player and "leaky=" not in player and "pacat" not in player
    assert "timeout -k 2 15" in player
    src = read(Path(ROOT) / "src/q1splash/q1splash.c")
    assert src.index("flock(lock_fd, LOCK_EX) < 0) {") < src.index("notify_ready();")
    assert src.index("notify_ready();") < src.index("hold_last_frame(fb,")
    assert "if (flock(lock_fd, LOCK_UN) < 0)" in src


@pytest.mark.parametrize("output", ["ready", "late", "absent", "hung"])
def test_splash_waits_for_real_output(tmp_path, output):
    import os

    if not shutil.which("bash") or not shutil.which("timeout") or sys.platform != "linux":
        pytest.skip("Linux playback wrapper needs bash and timeout")
    script = unit_block(read(DEVICE / "holo-bootsplash.sh"), "q1splash-play")
    assert "ExecStartPost=/usr/bin/touch /run/quest1-audio-ready" in read(AUDIO)
    # Replace device paths and sinks only. Exercise the real bounded polling loop.
    script = script[script.index("P=/run/user/"):]
    script = script.replace("-S $1", "-f pulse").replace("/run/quest1-audio-ready", "card")
    script = script.replace("timeout -k 1 8", "timeout -k 1 0.8")
    script = script.split(" |\n\tLD_PRELOAD", 1)[0]
    (tmp_path / "pulse").touch()
    if output != "absent":
        (tmp_path / "card").touch()
    for name, body in {
        "pactl": """
echo query >> events
if [ "$MODE" = hung ]; then sleep 4; fi
if [ "$MODE" = late ] && [ ! -f waiting ]; then
    touch waiting
    echo auto_null
else
    echo quest1-output
fi
""",
        "gst-launch-1.0": 'echo play >> events; echo "$@"',
    }.items():
        f = tmp_path / name
        f.write_text("#!/bin/sh\n" + body + "\n")
        f.chmod(0o755)
    result = subprocess.run(["bash", "-c", script], cwd=tmp_path, timeout=3, check=True,
                            env=dict(os.environ, MODE=output, PATH=str(tmp_path) + ":" + os.environ["PATH"]),
                            capture_output=True, text=True)
    events = (tmp_path / "events").read_text().splitlines()
    assert events == ["query"] * {"ready": 1, "late": 2, "absent": 0, "hung": 1}[output] + ["play"]
    assert ("pulsesink" in result.stdout) == (output in ("ready", "late"))
    assert "fdsink" in result.stdout


def test_battery_publishes_before_upower(tmp_path):
    script = read(DEVICE / "holo-battery.sh")
    unit = unit_block(script, "quest1-battery.service")
    assert "After=upower.service" not in unit and "Wants=upower.service" in unit
    helper = unit_block(script, "q1-battery").replace("/sys/class/power_supply", "./power").replace("/run/vpower", "./out")
    helper = helper.replace("sleep 5 &", "exit 0")
    for path, value in {"battery/capacity": 50, "battery/status": "Discharging",
                        "battery/charge_full": 3000000, "battery/current_now": 1000000,
                        "usb/online": 0, "dc/online": 0}.items():
        f = tmp_path / "power" / path
        f.parent.mkdir(exist_ok=True, parents=True)
        f.write_text(str(value) + "\n")
    stub = "busctl() { touch queried; }\nsystemctl() { touch queried; }\n"
    subprocess.run([sh_or_skip(), "-c", stub + helper], cwd=tmp_path, check=True, timeout=4)
    assert not (tmp_path / "queried").exists()
    values = {f.name: f.read_text().strip() for f in (tmp_path / "out").iterdir()}
    assert values == dict(battery_percent="50", battery_status="Discharging", ac_status="Disconnected",
                          secs_until_battery_full="0", secs_until_shutdown_request="5400")
    # a pass where nothing changed starts no program at all (2026-12-22: 24 every 5 s, most of what ran on the headset)
    loop = helper[helper.index("while :"):].replace("exit 0", "break", 1)
    before = helper[:helper.index("while :")].replace("mkdir -p", ": ")
    none = "".join("%s() { echo $0 >> started; }\n" % c for c in ("cat", "grep", "awk", "mv", "sleep", "busctl", "systemctl"))
    subprocess.run([sh_or_skip(), "-c", none + before + loop], cwd=tmp_path, check=True, timeout=4)
    assert not (tmp_path / "started").exists()


def test_splash_first_commit_waits_for_movie(tmp_path):
    """Exercise the actual lock and unlink handshake without a framebuffer."""
    cc = shutil.which("cc")
    if sys.platform != "linux" or not cc:
        pytest.skip("Linux flock test needs a host C compiler")
    src = read(Path(ROOT) / "src/q1splash/q1splash.c")
    hold = src[src.index("//! SteamVR has a picture"):src.index("static size_t read_full")]
    begin = src[src.index("static int begin_handoff"):src.index("// The last frame (in")]
    harness = r"""
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <linux/fb.h>
#define HOLD_FILE "hold"
#define OFF_FILE "off"
#include <stdint.h>
#include <string.h>
#include "quest1_splash_fade.h"
#undef Q1_FADE_FILE
#define Q1_FADE_FILE "fade"
struct buffer { uint32_t shows; };
static bool stop;
static int commits;
static uint32_t shown;
static int draw(struct buffer *b, const uint8_t *f, int w, int h) { memcpy(&b->shows, f, 4); return 0; }
static int commit(int fd, const struct buffer *b) { commits++; assert(b->shows <= shown); shown = b->shows; return 0; }
static void notify_ready(void) {
    int fd = open(HOLD_FILE, O_RDWR);
    assert(fd >= 0 && flock(fd, LOCK_EX | LOCK_NB) == -1 && errno == EWOULDBLOCK);
    close(fd);
}
""" + begin + hold + """
int main(void) {
    int lock_fd = begin_handoff();
    assert(lock_fd >= 0);
    int other = open(HOLD_FILE, O_RDWR);
    assert(other >= 0);
    assert(flock(other, LOCK_EX | LOCK_NB) == -1 && errno == EWOULDBLOCK);
    pid_t child = fork();
    assert(child >= 0);
    if (!child) {
        close(lock_fd);
        // as Monado: the logo is asked to go dark, and the panels are taken once it is
        close(open(Q1_FADE_FILE, O_WRONLY | O_CREAT, 0644));
        while (!access(Q1_FADE_FILE, F_OK))
            usleep(1000);
        assert(!flock(other, LOCK_EX));
        assert(!unlink(HOLD_FILE));
        _exit(0);
    }
    close(other);
    bool lit;
    struct buffer bufs[2] = {{0xffffffff}, {0xffffffff}};
    uint32_t logo = 0xffffffff;
    shown = logo;
    assert(hold_last_frame(-1, bufs, 0, (uint8_t *)&logo, 1, 1, lock_fd, &lit));
    assert(commits == Q1_FADE_OUT_FRAMES && shown == 0xff000000);
    int status;
    assert(waitpid(child, &status, 0) == child && status == 0);
    return 0;
}
"""
    subprocess.run([cc, "-I", str(Path(ROOT) / "src/monado/src/xrt/compositor/main"), "-x", "c", "-", "-o", "handoff"], input=harness, text=True,
                   cwd=tmp_path, check=True, timeout=15)
    subprocess.run(["./handoff"], cwd=tmp_path, check=True, timeout=5)


def test_splash_can_commit_while_waiting_for_audio(tmp_path):
    if sys.platform != "linux" or not shutil.which("bash"):
        pytest.skip("Linux playback wrapper")
    player = unit_block(read(DEVICE / "holo-bootsplash.sh"), "q1splash-play")
    player = player[player.index("P=/run/user/"):].split("LD_PRELOAD=", 1)[0]
    player = player.replace("/run/quest1-audio-ready", "card").replace("-S $1", "-f card")
    player = player.replace("timeout -k 1 8", "timeout -k 1 1")
    # Only the consumer can make the fake card ready. A serial audio wait times out.
    stub = 'pactl() { echo output; }\nexport -f pactl\n'
    player = player.replace("timeout -k 2 15 gst-launch-1.0", "echo")
    result = subprocess.run(["bash", "-c", stub + player + "{ touch card; cat; }"],
                            cwd=tmp_path, timeout=4, capture_output=True, text=True, check=True)
    assert "pulsesink" in result.stdout


def test_splash_ready_on_cached_commit_or_first_movie_frame(tmp_path):
    """Run the real playback loop with simulated display and decoder, including decode failure."""
    cc = shutil.which("cc")
    if sys.platform != "linux" or not cc:
        pytest.skip("Linux flock test needs a host C compiler")
    src = read(Path(ROOT) / "src/q1splash/q1splash.c")
    begin = src[src.index("static int begin_handoff"):src.index("// The last frame (in")]
    loop = src[src.index("int lock_fd = -1;"):]
    harness = r"""
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>
#include <linux/fb.h>
#define HOLD_FILE "hold"
#define OFF_FILE "off"
static int mode, reads, ready, commits, stop;
static void notify_ready(void) {
    assert(++ready == 1);
    assert(reads == (mode == 1 || mode == 2));
}
static int read_cache(void *p, size_t n) { memset(p, 0, n); return mode != 1; }
static int read_full(int fd, void *p, size_t n) {
    memset(p, 0, n);
    return reads++ || mode == 3 ? 0 : n;
}
static int commit(int fb, int *b) { return ++commits == 1 && mode == 2 ? -1 : 0; }
#define draw(...) 0
#define write_cache(...) ((void)0)
#define mark_lit() ((void)0)
#define mark_anim(t) ((void)0)
#define ANIM_FILE "anim"
#define hold_last_frame(...) true
""" + begin + """
static int play(void) {
    int w = 1, h = 1, fb = -1, bufs[2];
""" + loop + """
int main(void) {
    for (mode = 0; mode < 4; mode++) {
        reads = ready = commits = 0;
        assert(play() == (mode == 3));
        assert(ready == 1 && access(HOLD_FILE, F_OK) != 0);
    }
}
"""
    subprocess.run([cc, "-x", "c", "-", "-o", "player"], input=harness, text=True,
                   cwd=tmp_path, check=True, timeout=15)
    subprocess.run(["./player"], cwd=tmp_path, check=True, timeout=5)


def test_tracking_cpuset_scopes_post_start_to_service(tmp_path, monkeypatch):
    helper = unit_block(read(DEVICE / "holo-cpuset.sh"), "/q1-cpuset")
    ns = {}
    definitions, dispatch = helper.split("\ncmd = ", 1)
    exec(definitions, ns)
    events = []
    ns["run"] = lambda full, passes: events.append(("global", full, passes))
    monkeypatch.setattr(os, "getpid", lambda: 104)
    ns["target"] = lambda pid: {"101": "tracking", "102": "rest", "104": "tracking"}.get(pid)
    ns["move"] = lambda pid, group: events.append((pid, group))
    ns["weigh"] = lambda pid: None
    ns["M"] = str(tmp_path)
    (tmp_path / "tracking").mkdir()
    (tmp_path / "rest").mkdir()
    (tmp_path / "ui").mkdir()
    ns["SYSTEM_SLICE"] = str(tmp_path)
    unit = "android-sensors-hal.service"
    (tmp_path / unit).mkdir()
    # Another process may exit while systemd runs the post-start hook.
    (tmp_path / unit / "cgroup.procs").write_text("101\n102\n103\n104\n")

    def quick(*args):
        events.clear()
        monkeypatch.setattr(sys, "argv", ["q1-cpuset", "quick", *args])
        exec("cmd = " + dispatch, ns)
        return events.copy()

    assert quick(unit) == [("101", "tracking"), ("102", "rest")]
    for args in ((), ("android-ovrstub.service",), ("android-q1handsd.service",),
                 ("android-missing.service",)):
        assert quick(*args) == [("global", False, 1)]
    (tmp_path / "tracking").rmdir()
    assert quick(unit) == [("global", False, 1)]
    assert "ExecStartPost=-+/usr/local/sbin/q1-cpuset quick %n" in read(TRACKING)


def test_the_desktop_weighs_less_than_what_is_worn(tmp_path, monkeypatch):
    """Its group is made and given to the user, who enters it as the desktop starts; no pass takes anybody out of it."""
    ns = {}
    exec(unit_block(read(DEVICE / "holo-cpuset.sh"), "/q1-cpuset").split("\ncmd = ", 1)[0], ns)
    ns["CPU_M"] = str(tmp_path)
    d = tmp_path / ns["DESKTOP"]
    d.mkdir()
    for name, value in (("cpu.shares", "1024"), ("cpu.rt_period_us", "1000000"), ("cpu.rt_runtime_us", "0"), ("cgroup.procs", "55")):
        (d / name).write_text(value + "\n")
    owned = []
    monkeypatch.setattr(ns["os"], "chown", lambda p, u, g: owned.append((p, u, g)), raising=False)
    ns["desktop"]()
    assert int((d / "cpu.shares").read_text()) < 1024 and int((d / "cpu.rt_runtime_us").read_text()) > 0
    assert [(Path(p), u, g) for p, u, g in owned] == [(d / "cgroup.procs", 1000, 1000)] and (d / "cgroup.procs").read_text() == "55\n"
    assert ns["DESKTOP"] not in ns["STEAMUI"]  # (whose passes move out what they do not know)
    # every program of the desktop is started after it
    script = read(DEVICE / "steamos-nested-desktop")
    enter = script.index("/run/q1cpu/%s/cgroup.procs" % ns["DESKTOP"])
    assert enter < script.index("\nXvfb ") and "|| true" in script[enter:script.index("\n", enter)]


def test_a_quest_game_has_a_cpu_group_of_its_own(tmp_path, monkeypatch):
    """Every thread of Encore's engine, while it runs; Steam's two groups stay as they are (device/holo-cpuset.sh)."""
    ns = {}
    exec(unit_block(read(DEVICE / "holo-cpuset.sh"), "/q1-cpuset").split("\ncmd = ", 1)[0], ns)
    ns["CPU_M"] = str(tmp_path)
    for group in ns["STEAMUI"]:
        (tmp_path / group).mkdir()
        (tmp_path / group / "cpu.shares").write_text("1024\n")
        (tmp_path / group / "tasks").write_text("")
        (tmp_path / group / "cpu.rt_runtime_us").write_text("0\n")
    proc = {"/proc": ["10", "19", "20", "self"], "/proc/10/task": ["10"], "/proc/19/task": ["19"], "/proc/20/task": ["20", "21", "22"]}
    monkeypatch.setattr(ns["os"], "listdir", lambda p: proc[p])
    ns["comm"] = lambda pid: {"10": "bash", "19": "encore-cli", "20": "MainThread-UE4"}.get(pid)  # (as an Unreal game names itself)
    exe = {"/proc/10/exe": "/usr/bin/bash", "/proc/19/exe": "/e/current/encore-cli", "/proc/20/exe": "/e/current/encore-engine (deleted)"}
    monkeypatch.setattr(ns["os"], "readlink", lambda p: exe[p])
    moved = []
    real = open

    def fake(path, mode="r"):
        if str(path).endswith("tasks") and mode == "w":
            return type("F", (), dict(__enter__=lambda f: f, __exit__=lambda f, *a: None,
                                      write=lambda f, t: moved.append((os.path.basename(os.path.dirname(path)), t))))()
        return real(path, mode)

    ns["open"] = fake
    procs = ns["webhelpers"]()
    ns["steamui"](procs, procs.pop(ns["GAME"], []))
    assert sorted(moved) == [("game", "19"), ("game", "20"), ("game", "21"), ("game", "22")] and procs == {}
    assert (tmp_path / "game" / "cpu.shares").read_text() == "4096"
    # its frame's and its sound's realtime threads are allowed, within a budget; no other group's change
    assert [(tmp_path / g / "cpu.rt_runtime_us").read_text() for g in ("game", "steamui")] == ["90000", "0\n"]
    assert (tmp_path / "game" / "cpu.rt_period_us").read_text() == "100000"
    # it ended: whatever is left goes back to the root group
    proc["/proc"] = ["10"]
    (tmp_path / "game" / "tasks").write_text("22\n")
    moved.clear()
    ns["steamui"](ns["webhelpers"]())
    assert moved == [(tmp_path.name, "22")]


def test_a_realtime_budget_is_not_lent_between_cpus(tmp_path):
    """What a game that spins leaves to ordinary threads: nothing before 2026-12-28, since the other CPUs lent it theirs (device/holo-cpuset.sh)."""
    ns = {}
    exec(unit_block(read(DEVICE / "holo-cpuset.sh"), "/q1-cpuset").split("\ncmd = ", 1)[0], ns)
    ns.update(CPU_M=str(tmp_path), SCHED_FEATURES=str(tmp_path / "features"), RT_GLOBAL=str(tmp_path / "global"))
    ns["budgets"]()  # no debugfs yet: another pass does it
    assert not (tmp_path / "global").exists()
    for group in ("game", "desktop"):
        (tmp_path / group).mkdir()
    (tmp_path / "features").write_text("LB_BIAS RT_RUNTIME_SHARE NO_LB_MIN \n")
    ns["budgets"]()
    assert (tmp_path / "features").read_text() == "NO_RT_RUNTIME_SHARE"
    assert (tmp_path / "global").read_text() == (tmp_path / "cpu.rt_runtime_us").read_text() == "990000"
    assert [(tmp_path / g / "cpu.rt_runtime_us").read_text() for g in ("game", "desktop")] == ["90000", "4000"]
    # the kernel takes no groups above the whole: theirs are of a tenth of a second, the whole's of a second
    assert 90000 + 4000 < 990000 / 10
    (tmp_path / "features").write_text("LB_BIAS NO_RT_RUNTIME_SHARE NO_LB_MIN \n")
    (tmp_path / "global").unlink()
    ns["budgets"]()
    assert not (tmp_path / "global").exists()  # done once
    assert "\n    desktop()\n    budgets()\n" in read(DEVICE / "holo-cpuset.sh")  # after the groups are there


def test_the_thread_that_draws_a_game_has_a_cpu_alone():
    """The realtime threads leave CPU 6 while a game's thread has it to itself, and get it back after the game (device/holo-cpuset.sh)."""
    ns = {}
    exec(unit_block(read(DEVICE / "holo-cpuset.sh"), "/q1-cpuset").split("\ncmd = ", 1)[0], ns)
    fifo, reset, other = 1, 0x40000000, 0
    # the game: the thread that waits, the one that draws, another realtime one, a worker; SteamVR's, the sound's, an ordinary thread; the tracking's
    have = {20: ({7}, fifo | reset), 21: ({6}, fifo | reset), 22: ({4, 5, 6, 7}, fifo), 23: ({4, 5, 6, 7}, other),
            30: ({4, 5, 6}, fifo), 31: ({4, 5, 6, 7}, 2 | reset), 32: ({4, 5, 6, 7}, other), 40: ({0, 1, 2, 3}, fifo)}
    tasks = {"/proc": ["20", "30", "40", "self"], "/proc/20/task": ["20", "21", "22", "23"], "/proc/30/task": ["30", "31", "32"], "/proc/40/task": ["40"]}
    ns["target"] = lambda pid: "tracking" if pid == "40" else "rest"
    ns["os"] = types.SimpleNamespace(listdir=lambda p: tasks[p], sched_getaffinity=lambda t: set(have[t][0]), sched_getscheduler=lambda t: have[t][1],
                                     sched_setaffinity=lambda t, c: have.update({t: (set(c), have[t][1])}),
                                     SCHED_RESET_ON_FORK=reset, SCHED_FIFO=fifo, SCHED_RR=2)
    before = dict(have)
    ns["keep_rt_off"](["20"])
    assert {t: c for t, (c, _) in have.items()} == {20: {7}, 21: {6}, 22: {4, 5}, 23: {4, 5, 6, 7}, 30: {4, 5}, 31: {4, 5}, 32: {4, 5, 6, 7}, 40: {0, 1, 2, 3}}
    assert ns["keep_rt_off"](["20"]) == 0  # and it stays so
    ns["keep_rt_off"]([])
    assert have[30][0] == have[31][0] == {4, 5, 6} and have[32] == before[32] and have[40] == before[40]
    # a game without such a thread (one that waits and draws in turn has CPU 7): as without a game
    have[21] = ({4, 5, 6}, fifo)
    ns["keep_rt_off"](["20"])
    assert have[21][0] == have[30][0] == {4, 5, 6}


def test_steams_pages_may_use_the_trackings_cpus():
    """Steam's GPU process waited three times as long as it ran beside a 104 Hz stream, with CPUs 0-3 half idle (2026-12-24): its threads
    go there too, all but the pages' main threads, which keep CPU 7; the tracking keeps 0-3 to itself against everything else."""
    ns = {}
    exec(unit_block(read(DEVICE / "holo-cpuset.sh"), "/q1-cpuset").split("\ncmd = ", 1)[0], ns)
    proc = {"/proc/1/stat": "1 (steamwebhelper) S 0 1 1 0 0 0 0", "/proc/1/cgroup": "0::/system.slice/steam.service",
            "/proc/2/stat": "2 (vrcompositor) S 0 1 1 0 0 0 0", "/proc/2/cgroup": "0::/system.slice/quest1-steamvr.service",
            "/proc/3/stat": "3 (tracking (x)) S 0 1 1 0 0 0 0", "/proc/3/cgroup": "0::/system.slice/android-trackingservice.service",
            "/proc/4/stat": "4 (kworker) S 0 1 1 0 0 2097152", "/proc/4/cgroup": "0::/"}
    ns["open"] = lambda path, *a: io.StringIO(proc[path])
    assert [ns["target"](p) for p in "1234"] == ["ui", "rest", "tracking", None]
    assert ns["SETS"] == {"tracking": "0-3", "rest": "4-7", "ui": "0-7"}
    # threads: a page's main one, its others as Valve pins them or as this file did, and one that somebody else pinned
    have = {10: {2, 3, 4, 5, 6}, 11: {4, 5, 6}, 12: {5}, 20: {2, 3, 4, 5, 6}}
    ns["os"] = types.SimpleNamespace(sched_getaffinity=lambda t: have[t], sched_setaffinity=lambda t, c: have.update({t: c}))
    ns["widen"]({"10": (True, ["10", "11", "12"]), "20": (False, ["20"])})
    assert have == {10: {7}, 11: set(range(7)), 12: {5}, 20: set(range(7))}


@pytest.mark.parametrize("mode, expected", [("meta", 17), ("imu", 0)])
def test_tracking_boot_propagates_start_failure(tmp_path, mode, expected):
    (tmp_path / "mode").write_text(mode + "\n")
    stub = 'systemctl() { echo "$*" >> calls; return 17; }\n'
    script = read(TRACKING).replace("/etc/quest1-tracking", "./mode")
    result = subprocess.run([sh_or_skip(), "-c", stub + script, "tracking", "boot"],
                            cwd=tmp_path, timeout=5)
    assert result.returncode == expected
    calls = tmp_path / "calls"
    if mode == "meta":
        [start] = calls.read_text().splitlines()
        assert start.startswith("start ") and "--no-block" not in start
        assert "android-q1trackd" in start and "android-q1handsd" in start
    else:
        assert not calls.exists()


@pytest.mark.parametrize("hal, left, said", [("active", False, "stopped"), ("failed", False, "stopped"),
                                             ("inactive", True, "stopped"), ("inactive", False, "idle")])
def test_a_sleep_brings_back_a_tracking_whose_hal_died(tmp_path, hal, left, said):
    """The sensors HAL is not started again when it dies. The next sleep and wake do it, as they do for all the rest."""
    sh = sh_or_skip()
    text = read(TRACKING)
    (tmp_path / "tracking").write_text("meta\n")
    if left:
        (tmp_path / "sleep-stack").write_text("meta\n")
    script = """
SLEEPFILE=./sleep-stack
systemctl() {
	case "$1" in
	is-active) [ "$HAL" = active ] ;;
	is-failed) [ "$HAL" = failed ] ;;
	stop) echo stop >> ./did ;;
	esac
}
meta_up() { echo up >> ./did; HAL=active; }
""" + "".join(shell_func(text, f) for f in ("meta_stop", "meta_sleep", "meta_wake")) + "meta_sleep; meta_wake\n"
    r = subprocess.run([sh, "-e", "-c", script.replace("/etc/quest1-tracking", "./tracking")], cwd=tmp_path, capture_output=True,
                       text=True, env=dict(os.environ, HAL=hal), check=True)
    assert r.stdout.split() == [said]
    did = (tmp_path / "did").read_text().split() if (tmp_path / "did").exists() else []
    assert did == (["stop", "up"] if said == "stopped" else [])
    assert not (tmp_path / "sleep-stack").exists()


def test_hand_prep_can_overlap_tracking_but_gates_hands():
    text = read(TRACKING)
    prep = unit_block(text, "android-q1hands-prep.service")
    assert "Type=oneshot" in prep and "RemainAfterExit=yes" not in prep
    assert "Requires=android-tracking-setup.service" in prep
    assert "After=android-tracking-setup.service" in prep
    assert "android-trackingservice.service" not in prep
    assert "TemporaryFileSystem=/data/local/tmp" in prep
    assert "ExecStart=/usr/local/sbin/holo-android-tracking prepare-hands" in prep
    assert "prepare-hands) prepare_hands ;;" in text
    assert "RuntimeDirectory=q1track/vrapi" in prep
    hands = text.split("unit q1handsd ", 1)[1].split("PartOf=", 1)[0]
    assert "Requires=android-q1hands-prep.service" in hands
    assert "After=android-trackingservice.service android-q1hands-prep.service" in hands
    assert "ExecStartPre" not in hands


def test_vrapi_extract_selects_hand_dependencies(tmp_path):
    import zipfile

    if not shutil.which("bsdtar"):
        pytest.skip("bsdtar required for APK extraction")
    libs = ["libvrapiimpl.so", "libtrex_keyboard_tracking_asset_server_plugin.so",
            "libtrex_haptics_server_plugin.so", "liblib_trex_loader_shared.so", "libloaderimpl.so"]
    mesh = "hand_left.ovrhandmesh_v0"
    script = read(DEVICE / "q1-vrapi-extract.sh").replace("/system/priv-app/VrDriver/", "./")
    script = script.replace("/run/q1track/vrapi", "./vrapi")
    out = tmp_path / "vrapi"
    with zipfile.ZipFile(tmp_path / "VrDriver.apk", "w") as apk:
        for name in libs + ["libunrelated.so"]:
            apk.writestr("lib/arm64-v8a/" + name, name)
        apk.writestr("lib/armeabi-v7a/libloaderimpl.so", "wrong ABI")
        apk.writestr("res/raw/" + mesh, mesh, zipfile.ZIP_DEFLATED)

    def run(*args):
        return subprocess.run([sh_or_skip(), "-c", script, "extract", *args], cwd=tmp_path, timeout=5)

    assert run().returncode == 0
    assert {f.name: f.read_text() for f in out.iterdir()} == {n: n for n in libs + [mesh]}
    assert run("clean").returncode == 0 and not out.exists()
    with zipfile.ZipFile(tmp_path / "VrDriver.apk", "w") as apk:
        apk.writestr("res/raw/" + mesh, mesh)
    assert run().returncode != 0
    assert not out.exists()


def test_hand_prep_reuses_only_complete_unchanged_results(tmp_path):
    if sys.platform != "linux":
        pytest.skip("Linux stat metadata")
    text = read(TRACKING)
    fn = shell_func(text, "prepare_hands")
    fn = fn.replace("/system/priv-app/VrDriver/VrDriver.apk", "./apk")
    fn = fn.replace("/usr/local/sbin/q1-vrapi-extract", "./extract")
    fn = fn.replace("/data/local/tmp/q1handsd", "./converter")
    (tmp_path / "apk").write_text("version 1")
    extract = tmp_path / "extract"
    extract.write_text("#!/bin/sh\necho unpack >> calls\nmkdir -p vrapi\n[ ! -f fail-extract ]\n")
    extract.chmod(0o755)
    converter = tmp_path / "converter"
    converter.write_text("""#!/bin/sh
echo convert >> calls
echo skeleton > "$2"
[ ! -f fail-convert ] || exit 1
echo mesh > "$4"
""")
    converter.chmod(0o755)
    script = tmp_path / "tracking"
    script.write_text("set -e\nR=.\n" + fn + "\nprepare_hands\n")

    def run(count, ok=True):
        result = subprocess.run([sh_or_skip(), "tracking"], cwd=tmp_path, timeout=5)
        assert (result.returncode == 0) == ok
        assert (tmp_path / "calls").read_text().splitlines().count("convert") == count

    run(1)
    run(1)
    for count, name in enumerate(["handmesh.bin", "handskel.bin", "apk", "converter", "extract"], 2):
        path = tmp_path / name
        if name.endswith(".bin"):
            path.unlink()
        else:
            with path.open("a") as f:
                f.write("\n")
        run(count)
        run(count)
    (tmp_path / "handmesh.bin").write_text("damaged")
    (tmp_path / "fail-convert").touch()
    run(7)  # Best effort, but a failed conversion must never be cached.
    (tmp_path / "fail-convert").unlink()
    run(8)
    run(8)
    (tmp_path / "handskel.bin").unlink()
    (tmp_path / "fail-extract").touch()
    run(8, ok=False)


BOTH_OFF = ('{"dashboard":{"enableDashboard":false},'
            '"steamvr":{"startDashboardFromAppLaunch":false}}')


@pytest.mark.parametrize("settings,state,expected", [
    (None, None, ["vrdashboard"]),
    ("{", None, ["vrdashboard"]),
    ("{}", None, ["vrdashboard"]),
    ('{"dashboard":{"enableDashboard":false}}', None, ["vrdashboard"]),
    ('{"dashboard":{"enableDashboard":false},"steamvr":{"startDashboardFromAppLaunch":true}}', None, ["vrdashboard"]),
    ('{"dashboard":{"enableDashboard":true},"steamvr":{"startDashboardFromAppLaunch":false}}', None, ["vrdashboard"]),
    # Both switches off: the unit still runs vrdashboard while it is up, so keep waiting.
    (BOTH_OFF, "active", ["quest1-frame-dashboard.service", "vrdashboard"]),
    # Both switches off and the unit is gone: nothing will open the dashboard, skip the wait.
    (BOTH_OFF, "inactive", ["quest1-frame-dashboard.service"]),
    (BOTH_OFF, "failed", ["quest1-frame-dashboard.service"]),
])
def test_overlay_wait_respects_dashboard_settings(tmp_path, monkeypatch, settings, state, expected):
    source = read(DEVICE / "holo-desktop.sh")
    unit = unit_block(source, "quest1-apps.service")
    assert unit.index("vrcompositor") < unit.index("ExecStartPre=/usr/local/sbin/q1-wait-dashboard")
    config = tmp_path / ".local/share/Steam/config/steamvr.vrsettings"
    if settings is not None:
        config.parent.mkdir(parents=True)
        config.write_text(settings, encoding="utf-8")
    monkeypatch.setattr(Path, "home", lambda: tmp_path)
    calls = []

    def probe(cmd, **kwargs):
        calls.append(cmd[-1])
        if cmd[0] == "systemctl":
            return subprocess.CompletedProcess(cmd, 0, (state + "\n") if state else "")
        return subprocess.CompletedProcess(cmd, 0)

    monkeypatch.setattr(subprocess, "run", probe)
    exec(unit_block(source, "q1-wait-dashboard"), {"__name__": "__main__"})
    assert calls == expected


def test_first_boot_swap_does_not_wait_for_tmp_mount():
    setup = read(DEVICE / "native-setup.sh")
    unit = unit_block(setup, "quest1-swapfile.service")
    assert "After=local-fs.target" not in unit
    assert "RequiresMountsFor=/var/swap" in unit
    assert "After=systemd-remount-fs.service" in unit
    assert "Before=var-swap-swapfile.swap" in unit
    assert "ConditionPathExists=!/var/swap/swapfile" in unit


def test_tracking_setup_prepares_binder_before_nonroot_clients(tmp_path):
    text = read(TRACKING)
    setup = shell_func(text, "setup")
    command = next(line.strip() for line in setup.splitlines() if "/dev/ashmem" in line and "chmod" in line)
    for name in ("ashmem", "binder", "hwbinder", "vndbinder"):
        (tmp_path / name).touch(mode=0o600)
    subprocess.run([sh_or_skip(), "-c", command.replace("/dev/", "./")],
                   cwd=tmp_path, check=True, timeout=3)
    assert all(node.stat().st_mode & 0o777 == 0o666 for node in tmp_path.iterdir())
    assert "After=android-tracking-setup.service" in shell_func(text, "install_units")


def test_monado_stops_before_meta_tracking():
    # systemd stops in the reverse of After=: at a shutdown Monado (the panels) must go before Meta's tracking, or the
    # panels show the lost-tracking blue at once (2026-12-20). Ordering only: Monado runs without Meta's stack too.
    unit = unit_block(read(MONADO), "monado.service")
    after = set(" ".join(re.findall(r"^After=(.*)$", unit, re.M)).split())
    assert {"android-sensors-hal.service", "android-trackingservice.service", "android-q1trackd.service"} <= after
    for dep in ("Requires", "Wants", "BindsTo", "Requisite"):
        for line in re.findall(rf"^{dep}=(.*)$", unit, re.M):
            assert "android-trackingservice" not in line and "android-sensors-hal" not in line


def test_missing_firmware_is_refused_at_once():
    text = read(DEVICE / "holo-android-blobs.sh")
    rule = 'SUBSYSTEM=="firmware", ACTION=="add", ATTR{loading}="-1"'
    assert rule in text
    # before anything asks for the modem, whose optional file is missing; the timeout bounds what comes before udev
    assert text.index(rule) < text.index("/sys/class/firmware/timeout")


def test_prefetch_reads_what_exists_and_never_fails(tmp_path):
    text = read(DEVICE / "holo-perf.sh")
    unit = unit_block(text, "quest1-prefetch.service")
    # its output is the files themselves: never in the journal, never something the boot waits for
    assert "StandardOutput=null" in unit and "Type=exec" in unit and "Nice=19" in unit
    assert re.search(r"systemctl enable (?:.*\\\n)?.*quest1-prefetch\.service", text)
    sh = shutil.which("sh")
    if not sh or sys.platform == "win32":
        pytest.skip("no POSIX sh on this PC")
    body = text.split("cat > /usr/local/sbin/quest1-prefetch <<'EOF'\n", 1)[1].split("\nEOF\n", 1)[0]
    steam, vr = tmp_path / "Steam", tmp_path / "vr"
    body = body.replace("/home/steamos/.local/share/Steam", str(steam)).replace("/opt/steamvr/bin", str(vr))
    r = subprocess.run([sh, "-c", body], capture_output=True)
    assert r.returncode == 0 and r.stdout == b""  # nothing installed yet
    (steam / "steamrtarm64").mkdir(parents=True)
    (vr / "vrwebhelper" / "linuxarm64").mkdir(parents=True)
    (steam / "steamrtarm64" / "libcef.so").write_bytes(b"steam")
    (vr / "vrwebhelper" / "linuxarm64" / "libcef.so").write_bytes(b"vr")
    r = subprocess.run([sh, "-c", body], capture_output=True)
    assert r.returncode == 0 and r.stdout == b"steamvr" and r.stderr == b""


def test_sshd_enabled_after_openssh_is_installed():
    # native-setup.sh runs in the setup step, before pkgs installs openssh: its `systemctl enable sshd` found no
    # unit and was skipped, and a freshly built image came up without SSH (docs/rootfs-build.md, 2026-12-21).
    install = read(DEVICE / "install-image.sh")
    assert any(re.fullmatch(r"systemctl enable( \S+)* sshd\.service( \S+)*", ln.strip())
               for ln in install.splitlines() if ln.strip() and not ln.strip().startswith("#"))
    setup = read(DEVICE / "native-setup.sh")
    assert not any(re.match(r"systemctl enable\b.*\bsshd\.service\b", ln.strip())
                   for ln in setup.splitlines() if ln.strip() and not ln.strip().startswith("#"))


def test_installer_image_copies_the_modules_the_agent_imports():
    # tools/build-boot.sh's installer.img holds installer/ for agent.py (the micro Linux), which runs update.py and what
    # it imports. A module left out made the agent crash-loop at import once (ModuleNotFoundError: frame_ota).
    boot = read(Path(ROOT) / "tools/build-boot.sh")
    m = re.search(r'cp agent\.py.*?root/installer/', boot, re.S)
    assert m, "the installer image's cp line moved"
    copy, installer, todo, seen = m.group(0), Path(ROOT) / "installer", ["agent.py", "update.py", "sources.json"], set()
    while todo:
        name = todo.pop()
        if name in seen:
            continue
        seen.add(name)
        assert name in copy, f"installer/{name} is not copied into the installer image"
        if not name.endswith(".py"):
            continue
        text = read(installer / name)
        mods = re.findall(r"(?m)^\s*from\s+(\w+)", text)
        for names in re.findall(r"(?m)^\s*import\s+([\w, ]+)", text):
            mods += re.findall(r"\w+", names)
        for mod in mods:
            if (installer / (mod + ".py")).is_file():
                todo.append(mod + ".py")


def test_vrserver_gets_its_weight_from_the_unit(tmp_path):
    """The unit is written by an unquoted heredoc: $MAINPID must reach systemd, and its command must write the weight of
    the main process's own scheduling group (vrcompositor's real-time render thread waits for vrserver's answers)."""
    sh = sh_or_skip()
    text = read(DEVICE / "holo-frame-mode.sh")
    start = text.index("cat > /etc/systemd/system/quest1-steamvr.service <<EOF\n")
    body = text[start:text.index("\nEOF\n", start) + 5].replace("/etc/systemd/system/quest1-steamvr.service", "unit")
    subprocess.run([sh, "-c", body], cwd=tmp_path, check=True, env=dict(os.environ, ENV="", MAINPID="wrong"))
    post = [l for l in (tmp_path / "unit").read_text().splitlines() if l.startswith("ExecStartPost=")]
    # only then has the process its own session when ExecStartPost runs (missed in one boot of four)
    assert "Type=exec" in (tmp_path / "unit").read_text().splitlines()
    assert len(post) == 1 and post[0].startswith("ExecStartPost=-+/bin/sh -c '") and post[0].endswith("'")
    command = post[0].split("'", 1)[1][:-1].replace("/proc/", "proc-")
    subprocess.run([sh, "-c", command.replace("/autogroup", "-autogroup")], cwd=tmp_path, check=True, env=dict(os.environ, MAINPID="42"))
    assert (tmp_path / "proc-42-autogroup").read_text().strip() == "-10"


def test_what_the_picture_needs_is_never_given_up():
    """systemd stops restarting a unit past its start limit, and the headset then stays black (SteamVR, Monado) or dark blue
    (the tracking) until a reboot, as on 2026-12-22. No limit for these, and a pause between two starts."""
    wanted = {
        "holo-frame-mode.sh": ["system/quest1-steamvr.service", "system/quest1-frame-dashboard.service"],
        "holo-monado.sh": ["system/monado.service"],
        "holo-android-hals.sh": ["android-hwservicemanager.service", "android-$1.service"],
        "holo-android-tracking.sh": ["android-$1.service"],
    }
    for script, units in wanted.items():
        text = read(DEVICE / script)
        for unit in units:
            m = re.search(r"cat > \S*" + re.escape(unit) + r" <<'?EOF'?\n(.*?)\nEOF\n", text, re.S)
            assert m, "%s: no %s" % (script, unit)
            head, service = m.group(1).split("\n[Service]\n")
            assert re.findall(r"^StartLimit\w+=.*$", head, re.M) == ["StartLimitIntervalSec=0"], unit
            assert int(re.search(r"^RestartSec=(\d+)", service, re.M).group(1)) >= 1, unit


def test_steamvr_starts_over_a_vrserver_of_somebody_elses():
    """One that a program had started while there was none kept SteamVR from starting until a reboot (2026-12-24)."""
    unit = read(DEVICE / "holo-frame-mode.sh").split("cat > /etc/systemd/system/quest1-steamvr.service <<EOF\n")[1].split("\nEOF\n")[0]
    end = "ExecStartPre=-+/usr/bin/pkill -KILL -x vrserver\n"  # as root, and no failure when there is none
    assert end in unit and unit.index(end) < unit.index("ExecStart=/usr/local/bin/steamvr-q1 vrserver")


def test_steamvr_gives_a_game_every_frame():
    """vrcompositor, which has its surroundings from this unit, gave a game every second frame as soon as the GPU was nearly full (2026-12-28)."""
    unit = read(DEVICE / "holo-frame-mode.sh").split("cat > /etc/systemd/system/quest1-steamvr.service <<EOF\n")[1].split("\nEOF\n")[0]
    script = unit_block(read(DEVICE / "holo-frame-mode.sh"), "/quest1-frame-settings")
    ns = {"__name__": "x"}
    exec(script, ns)
    assert "\nEnvironmentFile=-%s\n" % ns["ENV"] in unit and unit.index("/quest1-frame-settings\n") < unit.index("ExecStart=")
    assert ns["every_frame"]({"steamvr": {"motionSmoothing": False}, "steam.app.1": {"framesToThrottle": 0}, "x": 3}) == "__STEAMVR_OVERRIDE_PPF=1\n"
    # a limit that somebody chose for a game in SteamVR's settings holds: the variable would go before it
    assert ns["every_frame"]({"steam.app.1": {"framesToThrottle": 1}}) == ns["every_frame"]({"steam.app.1": {"additionalFramesToPredict": 2}}) == ""


def test_what_a_path_unit_starts_has_no_start_limit():
    """Asked for more than 5 times in 10 s (a setting switched to and fro, Steam's update channel), systemd refuses the service and
    ends the .path unit with it ("unit-start-limit-hit"): the setting did nothing more until a restart (2026-12-24)."""
    paths, units = [], {}
    for p in sorted(DEVICE.glob("*.sh")):
        for m in re.finditer(r"(\S+)\.(path|service) <<\s*'?(\w+)'?\n(.*?)\n\3\n", read(p), re.S):
            name = m[1].rsplit("/", 1)[-1]
            if m[2] == "path":
                other = re.search(r"^Unit=(\S+)\.service$", m[4], re.M)
                paths.append(other[1] if other else name)
            else:
                units[name] = m[4]
    assert {"q1-log", "q1-mains", "quest1-update", "q1-cpuset-quick"} <= set(paths)
    for name in paths:
        assert "\nStartLimitIntervalSec=0\n" in units[name].split("\n[Service]\n")[0], name


def test_a_boot_oneshot_remains_active():
    """Each unit that starts asks for sysinit.target again, and so for what that one wants: a oneshot that did not remain active
    ran again each time, until systemd gave up on it (quest1-cpufreq "failed" on a fresh install, 2026-12-23)."""
    units = {}
    for p in sorted(DEVICE.glob("*.sh")):
        for m in re.finditer(r"(\S+\.service) <<\s*'?(\w+)'?\n(.*?)\n\2\n", read(p), re.S):
            units[p.name + ": " + m[1].rsplit("/", 1)[-1]] = m[3]
    early = {n: t for n, t in units.items() if re.search(r"^WantedBy=.*(sysinit|basic)\.target", t, re.M) and "Type=oneshot" in t}
    assert "holo-perf.sh: quest1-cpufreq.service" in early
    assert not [n for n, t in early.items() if not re.search(r"^RemainAfterExit=(yes|true)$", t, re.M)]


def test_no_udev_rule_waits_for_systemd_at_the_start():
    """A rule's systemd-run can come before systemd answers; at the start there is nothing to play anyway (2026-12-23)."""
    for p in sorted(DEVICE.glob("*.sh")):
        for line in read(p).splitlines():
            if "RUN+=" in line and "systemd-run" in line and not line.lstrip().startswith("#"):
                assert 'TEST=="/run/q1-charge-online"' in line, "%s: %s" % (p.name, line)
    assert "/run/q1-charge-online" in read(DEVICE / "holo-chargesound.sh").split("ExecStart=/usr/local/sbin/q1-chargesound init")[0]


def test_kernel_never_loses_the_end_of_a_program():
    """The pidfd backport wakes who waits from do_notify_parent(): exit_state must be set before (2026-12-23, starts of 96 s)."""
    p = read(Path(ROOT) / "kernel/pidfd-exit-race.patch")
    assert p.index("+\ttsk->exit_state = EXIT_ZOMBIE;") < p.index("-\ttsk->exit_state = autoreap ?")
    assert 'apply "$P/kernel/pidfd-exit-race.patch"' in read(Path(ROOT) / "tools/build-boot.sh")


def test_kernel_keeps_a_link_whose_encryption_requests_collided():
    """A device that asks for encryption at the same moment as we do was dropped 0.5 s after its pairing (2026-12-23, a Nest Hub)."""
    p = read(Path(ROOT) / "kernel/bt-encrypt-collision.patch")
    added = "\n".join(line[1:] for line in p.splitlines() if line.startswith("+") and not line.startswith("+++"))
    assert "ev->status == 0x23 || ev->status == 0x2a" in added and "conn->enc_collisions < 3" in added
    # the work ends with its connection, and takes no lock hci_conn_del holds while it waits for it
    assert "cancel_delayed_work_sync(&conn->enc_again_work);" in added and "hci_dev_lock" not in added
    build = read(Path(ROOT) / "tools/build-boot.sh")
    assert build.index('apply "$P/kernel/bt-wcn3990.patch"') < build.index('apply "$P/kernel/bt-encrypt-collision.patch"')


def test_kernel_has_its_own_name():
    config = re.findall(r'^CONFIG_LOCALVERSION="(.*)"$', read(Path(ROOT) / "kernel/steamos.config"), re.M)
    assert config == ["-monterey-proteus"]
    assert re.search(r"^\s*export LOCALVERSION=$", read(Path(ROOT) / "tools/build-boot.sh"), re.M)   # no "+" at its end


def test_metas_partitions_are_locked_and_what_we_write_is_not():
    text = MODEM.read_text(encoding="utf-8")
    locked = re.search(r'^LOCKED="([^"]+)"$', text, re.M).group(1).split()
    assert {"xbl_a", "xbl_b", "abl_a", "abl_b", "tz_a", "tz_b", "persist", "private", "vision", "modem_a", "modem_b"} <= set(locked)
    assert not {"boot_a", "boot_b", "userdata", "modemst1", "modemst2", "fsg", "fsc", "misc"} & set(locked)
    prep = text[text.index("\nprep() {"):text.index("\nwait_proc() {")]
    assert "blockdev --setro" in prep and prep.index("blockdev --setro") < prep.index("mount -t ext4")
    assert all("-o ro,noload" in l for l in prep.splitlines() if "by-name/private" in l)


def test_boot_led_marker():
    """q1splash says when the movie plays, q1-led reads the same file (docs/power-led.md)."""
    with open(os.path.join(ROOT, "src", "q1splash", "q1splash.c"), encoding="utf-8") as f:
        splash = f.read()
    with open(os.path.join(ROOT, "src", "q1led", "q1led.c"), encoding="utf-8") as f:
        led = f.read()
    path = re.search(r'#define ANIM_FILE "([^"]+)"', splash).group(1)
    assert re.search(r'#define BOOT_ANIM "([^"]+)"', led).group(1) == path
    # there from the first animated frame to the end of the loop, however it ends
    start = splash.index("mark_anim(t);")
    assert splash.index("while (frame && !stop") < start < splash.index("unlink(ANIM_FILE); // the movie is over")


def test_the_led_comes_back_after_a_crash():
    with open(os.path.join(ROOT, "device", "holo-battery.sh"), encoding="utf-8") as f:
        unit = f.read().split("quest1-led.service <<'EOF'\n", 1)[1].split("\nEOF", 1)[0].splitlines()
    assert "Restart=on-failure" in unit and "RestartSec=5" in unit


def test_the_rooms_map_is_every_versions(tmp_path):
    """/vision was in the version's own root: after an update or a way back the engine had another map than the number, the anchors and the
    playspace of the shared folders were made with."""
    if sys.platform == "win32" or os.geteuid() != 0:
        pytest.skip("needs root on Linux")
    text = read(Path(ROOT) / "device" / "holo-android-tracking.sh")
    top = tmp_path / "top"
    maps = {"vision": 100, "sysroot/quest1/roots/1-a/vision": 300, "sysroot/quest1/roots/2-b/vision": 200}
    for d, t in maps.items():
        m = top / d / "insideout" / "mapdb"
        m.mkdir(parents=True)
        (m / "map").write_text(d)
        os.utime(m, (t, t))
    (top / "data").mkdir()

    def start():
        r = subprocess.run(["bash", "-c", shell_func(text, "vision") + 'vision "$1"', "-", str(top)], capture_output=True, text=True)
        assert r.returncode == 0, r.stderr
        return (top / "vision/insideout/mapdb/map").read_text()

    def unmount():  # ("target is busy" now and then while the other tests load the disk, 2026-12-27)
        for _ in range(50):
            if subprocess.run(["umount", str(top / "vision")], capture_output=True).returncode == 0:
                return
            time.sleep(0.2)
        raise AssertionError("still busy: %s" % (top / "vision"))
    try:
        assert start() == "sysroot/quest1/roots/1-a/vision", "the newest one, the first time"
        assert start() == "sysroot/quest1/roots/1-a/vision", "mounted once"
        assert sum(l.split()[4] == str(top / "vision") for l in open("/proc/self/mountinfo")) == 1
        (top / "vision/insideout/mapdb/map").write_text("a new room")
    finally:
        unmount()
    # another version starts: its own old map is not what it gets
    assert (top / "vision/insideout/mapdb/map").read_text() == "vision"
    try:
        assert start() == "a new room"
    finally:
        unmount()
    setup = shell_func(text, "setup")
    assert setup.index('vision ""') < setup.index("/vision/tempMaps")
    unit = text.split("android-q1anchord-restore.service <<'EOF'\n", 1)[1].split("\nEOF", 1)[0].splitlines()
    assert "After=android-tracking-setup.service" in unit


def test_tmp_cleanup_leaves_our_state():
    """systemd takes what is older than 10 days out of /tmp: all of ours, once the network has set the clock of a headset that was off that long."""
    text = read(Path(ROOT) / "device" / "holo-steam-session.sh")
    line = next(l for l in text.splitlines() if l.endswith("> /etc/tmpfiles.d/quest1-tmp.conf"))
    kept = re.findall(r"'([^' ]*\*)'", line) + ["steamvr"]
    assert "'x /tmp/%s\\n'" in line and line.split(" > ")[0].endswith(" steamvr")
    names = set()
    for f in [*Path(ROOT, "device").iterdir(), *Path(ROOT, "src").rglob("*.[ch]*")]:
        if f.is_file():
            names |= set(re.findall(r"/tmp/((?:quest1|q1)[a-z0-9-]*)", f.read_text(encoding="utf-8", errors="replace")))
    assert len(names) > 10
    assert [n for n in names if not any(n.startswith(k.rstrip("*")) for k in kept) and n not in ("quest1", "q1")] == []


def test_a_modem_helper_that_comes_late_does_not_end_the_stage(tmp_path):
    sh = sh_or_skip()
    text = read(Path(ROOT) / "device" / "holo-android-modem.sh")
    rpc = shell_func(text, "rpc")
    assert "return 1; }" not in rpc.split("rpc-starting", 2)[2], "nothing after the start gives the stage up"
    d = tmp_path / "L"
    d.mkdir()
    stub = tmp_path / "wait"
    stub.write_text("wait_proc() { echo \"$1 $2\" >> %s/asked; [ \"$1\" != pd-mapper ]; }\nsetsid() { :; }\nsleep() { :; }\n" % d)
    r = subprocess.run([sh, "-c", "L=%s E= V=/v\n%s%s%s\nrpc" % (d, stub.read_text(), shell_func(text, "rpc_up"), rpc)], capture_output=True, text=True)
    assert r.returncode == 0 and (d / "rpc").exists() and not (d / "rpc-starting").exists(), r.stderr
    assert "pd-mapper is not seen" in r.stderr
    assert (d / "asked").read_text().split() == ["qrtr-ns", "600", "pd-mapper", "600", "rmt_storage", "600", "tftp_server", "600"]
