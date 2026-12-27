"""Exercise the real victim selection against a temporary proc tree, without the daemon or signals."""
from pathlib import Path
import re
import subprocess
import sys

import pytest


@pytest.mark.skipif(sys.platform != "linux", reason="Linux proc and scheduler APIs")
def test_memguard_one_scan(root, tmp_path, build_native):
    source = (Path(root) / "src/memguard/q1_memguard.c").read_text(encoding="utf-8")
    helpers, main = source.split("int main(void)")
    selection = main[main.index("char comm[64]"):main.index("if (pid < 0) {")]
    # Count status reads even if the selected process is the last resort or none qualifies.
    helpers = helpers.replace('"/proc', '"./proc').replace(
        'int fd = open(path,', 'if (strstr(path, "/status")) reads++; int fd = open(path,')
    exe = build_native("static int reads;\n" + helpers + "int main(void) {\n" + selection + r"""
        printf("%d %ld %d\n", pid, mb, reads);
        return 0;
    }
    """, lang="c", flags=["-I" + str(Path(root) / "src/memguard")])

    proc = tmp_path / "proc"
    proc.mkdir()

    def add(pid, name, mb, path, parent=1, adj=0):
        task = proc / str(pid)
        task.mkdir()
        (task / "exe").symlink_to(path)
        (task / "oom_score_adj").write_text(str(adj))
        (task / "status").write_text(f"Name:\t{name}\nPPid:\t{parent}\nVmRSS:\t{mb * 1024} kB\n")

    def check(pid, mb=None, parents=0):
        result = subprocess.check_output([exe], cwd=tmp_path, text=True, timeout=5)
        selected, rss, reads = map(int, result.split())
        assert reads == len(list(proc.iterdir())) + parents
        assert selected == pid
        if mb is not None:
            assert rss == mb

    add(1, "systemd", 512, "/usr/lib/systemd/systemd")
    add(2, "steamwebhelper", 600, "/opt/steam/helper", adj=200)
    add(3, "vrcompositor", 700, "/opt/steamvr/compositor", adj=300)
    add(4, "small", 100, "/app/small")
    check(-1)
    add(5, "steamwebhelper", 400, "/opt/steam/helper", adj=300)
    add(6, "steamwebhelper", 380, "/opt/steam/helper", adj=400)
    check(5, 400, parents=1)  # one more read a parent, only once it is chosen
    # the whole web UI goes, not one of its renderers: SteamVR crashes when a page dies alone (issue #12)
    add(11, "steam", 90, "/opt/steam/steam")
    add(12, "steamwebhelper", 90, "/opt/steam/helper", parent=11)
    add(13, "steamwebhelper", 10, "/opt/steam/helper", parent=12)
    add(14, "steamwebhelper", 450, "/opt/steam/helper", parent=13, adj=300)
    check(12, 450, parents=6)
    add(7, "game", 200, "/library/steamapps/common/game")
    check(7, 200)
    add(15, "encore-engine", 250, "/home/steamos/.local/share/encore/engine/1/encore-engine")
    check(15, 250)
    add(8, "browser", 300, "/app/browser")
    check(8, 300)
    add(9, "tab", 120, "/app/browser", parent=8)
    add(10, "tab", 130, "/app/browser", parent=8)
    check(10, 130)


def test_webtrim_units_delegate_their_cgroup(root):
    """Each unit whose web UI q1-memguard limits delegates its cgroup with its processes in "main": without it the
    unit's own cgroup holds processes and the memory controller can't be enabled for the "webui" subgroup."""
    header = (Path(root) / "src/memguard/q1_webtrim.h").read_text(encoding="utf-8")
    rows = re.findall(r'^\t\{"([\w.-]+\.service)", "(\w+)", "\w+", \{(?:NULL|"[^}]+)\}, ([\d, ]+)\},', header, re.M)
    units = sorted({r[0] for r in rows})
    assert units == ["quest1-frame-dashboard.service", "steam.service"] and len(rows) == 3
    # the dashboard's subgroups keep the protection its unit has (MemoryLow=): a subgroup with 0 is not protected
    keep, game_keep, low, hidden_low, main_low, unit_low = map(int, next(r for r in rows if r[0] == units[0])[2].split(", "))
    assert low > 0 and main_low > 0 and low + main_low < 400 and hidden_low == 0 and unit_low == 0
    scripts = "".join(p.read_text(encoding="utf-8") for p in (Path(root) / "device").glob("*.sh"))
    for unit in units:
        start = scripts.index("cat > /etc/systemd/system/%s <<" % unit)
        block = scripts[start:scripts.index("\nEOF", start)]
        assert "\nDelegate=memory\n" in block and "\nDelegateSubgroup=main\n" in block, unit


def test_webtrim_looks_where_a_restarted_web_ui_starts(root):
    """vrserver starts the dashboard again after its web UI ended, in its own unit: q1-memguard looks there too."""
    header = (Path(root) / "src/memguard/q1_webtrim.h").read_text(encoding="utf-8")
    row = re.search(r'"vrwebhelper", \{([^}]+)\}', header)
    also = re.findall(r'"([\w.-]+)"', row.group(1))
    assert "quest1-steamvr.service" in also
    scripts = "".join(p.read_text(encoding="utf-8") for p in (Path(root) / "device").glob("*.sh"))
    for unit in also:
        assert "/etc/systemd/system/%s" % unit in scripts, unit
    size = int(re.search(r"const char \*also\[(\d+)\]", header).group(1))
    assert len(also) <= size


def test_webtrim_flag_is_the_drivers(root):
    """The SteamVR driver writes the file q1-memguard reads, and takes it away when the dashboard opens."""
    header = (Path(root) / "src/memguard/q1_webtrim.h").read_text(encoding="utf-8")
    flag = re.search(r'#define WEBTRIM_FLAG "([^"]+)"', header).group(1)
    driver = (Path(root) / "src/steamvr-quest1/driver_quest1.cpp").read_text(encoding="utf-8")
    assert 'kDashboardHidden[] = "%s"' % flag in driver
    assert "DashboardHidden(e.eventType == VREvent_DashboardDeactivated)" in driver


@pytest.mark.skipif(sys.platform != "linux", reason="a shell script with Linux tools")
def test_gameswap_puts_everything_back(root, tmp_path):
    """quest1-gameswap on|off (device/holo-perf.sh): the kernel's settings as they were after it, whatever was called twice, and no file left."""
    setup = (Path(root) / "device/holo-perf.sh").read_text(encoding="utf-8")
    script = tmp_path / "gameswap"
    script.write_text(setup.split("cat > /usr/local/sbin/quest1-gameswap <<'EOF2'\n")[1].split("\nEOF2\n")[0] + "\n", encoding="utf-8")
    vm, queue, tools = tmp_path / "proc/sys/vm", tmp_path / "block/sda/queue", tmp_path / "bin"
    for folder in (vm, queue, tools):
        folder.mkdir(parents=True)
    values = {vm / "extra_free_kbytes": "98304", vm / "page-cluster": "0", queue / "read_ahead_kb": "128"}
    for path, value in values.items():
        path.write_text(value + "\n")
    swaps, file = tmp_path / "proc/swaps", tmp_path / "swap/games"
    swaps.write_text("Filename Type Size Used Priority\n/dev/zram0 partition 1 0 100\n")
    fakes = {"fallocate": 'touch "$3"', "mkswap": ":", "swapon": 'echo "$3 file 1 0 $2" >> %s; echo on >> %s' % (swaps, tmp_path / "calls"),
             "swapoff": 'grep -v "^$1 " %s > %s.n; mv %s.n %s; echo off >> %s' % (swaps, swaps, swaps, swaps, tmp_path / "calls"),
             "ionice": 'shift 2; exec "$@"', "nice": 'shift 2; exec "$@"'}
    for name, body in fakes.items():
        (tools / name).write_text("#!/bin/sh\n" + body + "\n")
        (tools / name).chmod(0o755)
    state = tmp_path / "state"
    env = {"PATH": "%s:/usr/bin:/bin" % tools, "Q1_GAMESWAP_FILE": str(file), "Q1_GAMESWAP_STATE": str(state),
           "Q1_GAMESWAP_PROC": str(tmp_path / "proc"), "Q1_GAMESWAP_BLOCK": str(tmp_path / "block")}

    def run(what):
        return subprocess.run(["sh", str(script), what], env=env, timeout=10).returncode

    assert run("on") == 0 and run("on") == 0
    assert [p.read_text().strip() for p in values] == ["8192", "3", "16"]
    assert file.exists() and state.exists() and "%s file 1 0 200" % file in swaps.read_text()
    assert run("off") == 0
    assert [p.read_text().strip() for p in values] == list(values.values())
    assert not file.exists() and not state.exists() and str(file) not in swaps.read_text()
    assert (tmp_path / "calls").read_text().split() == ["on", "off"]
    # no room on the storage: the rest is done all the same, and nothing stays
    (tools / "fallocate").write_text("#!/bin/sh\ntouch \"$3\"; exit 1\n")
    assert run("on") == 0
    assert not file.exists() and [p.read_text().strip() for p in values] == ["8192", "3", "16"]
    assert run("off") == 0 and [p.read_text().strip() for p in values] == list(values.values())


def test_the_guard_runs_the_script_that_is_installed(root):
    header = (Path(root) / "src/memguard/q1_webtrim.h").read_text(encoding="utf-8")
    setup = (Path(root) / "device/holo-perf.sh").read_text(encoding="utf-8")
    assert '#define WEBTRIM_SHORT "/usr/local/sbin/quest1-gameswap"' in header and "cat > /usr/local/sbin/quest1-gameswap <<'EOF2'" in setup
    assert '#define WEBTRIM_SHORT_STATE "/run/quest1-gameswap"' in header and "S=${Q1_GAMESWAP_STATE:-/run/quest1-gameswap}" in setup


def test_the_menus_are_woken_by_every_menu_button(root):
    """Beside a PC game the menus' web UIs stand still, and one that does so opens no dashboard: the driver lets them go on at the press, for
    each kind of controller, and vrdash before it asks for the dashboard (src/memguard/q1_menuhold.h, 2026-12-27)."""
    d = Path(root) / "src/steamvr-quest1"
    for name, button in (("controllers.cpp", "C_SYSTEM_CLICK"), ("wmr.cpp", "C_SYSTEM")):
        text = (d / name).read_text(encoding="utf-8")
        assert re.search(r"if \(c == %s && v != 0\)\s*menuhold_wake\(\);.*?UpdateScalarComponent" % button, text, re.S), name
    vrdash = (d / "vrdash.cpp").read_text(encoding="utf-8")
    assert vrdash.count("menuhold_wake();") == 2
    asks = [vrdash.rfind("menuhold_wake();", 0, m.start()) for m in re.finditer(r"->ShowDashboard\(", vrdash)]
    assert asks and min(asks) > 0
