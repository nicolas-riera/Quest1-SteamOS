"""Exercise the real victim selection against a temporary proc tree, without the daemon or signals."""
from pathlib import Path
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
    import re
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
    import re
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
    import re
    header = (Path(root) / "src/memguard/q1_webtrim.h").read_text(encoding="utf-8")
    flag = re.search(r'#define WEBTRIM_FLAG "([^"]+)"', header).group(1)
    driver = (Path(root) / "src/steamvr-quest1/driver_quest1.cpp").read_text(encoding="utf-8")
    assert 'kDashboardHidden[] = "%s"' % flag in driver
    assert "DashboardHidden(e.eventType == VREvent_DashboardDeactivated)" in driver


def test_steamvr_s_web_ui_waits_for_the_file_that_the_guard_makes(root):
    """The other starter, Steam's, takes the name from the header itself (src/memtrim)."""
    header = (Path(root) / "src/memguard/q1_webtrim.h").read_text(encoding="utf-8")
    file = header.split('#define WEBAWAY_FILE "')[1].split('"')[0]
    assert "while [ -e %s ]; do" % file in (Path(root) / "device/holo-steamvr.sh").read_text(encoding="utf-8")
    button = (Path(root) / "src/steamvr-quest1/web_away.h").read_text(encoding="utf-8")
    asked = header.split('#define WEBAWAY_ASKED "')[1].split('"')[0]
    assert '*kAway = "%s", *kAsked = "%s"' % (file, asked) in button
    assert "if rm %s 2>/dev/null" % asked in (Path(root) / "device/holo-steamvr.sh").read_text(encoding="utf-8")
    assert "access(WEBAWAY_FILE, F_OK)" in (Path(root) / "src/memtrim/quest1_memtrim.c").read_text(encoding="utf-8")
