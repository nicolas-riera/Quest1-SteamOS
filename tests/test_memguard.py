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
    """, lang="c")

    proc = tmp_path / "proc"
    proc.mkdir()

    def add(pid, name, mb, path, parent=1, adj=0):
        task = proc / str(pid)
        task.mkdir()
        (task / "exe").symlink_to(path)
        (task / "oom_score_adj").write_text(str(adj))
        (task / "status").write_text(f"Name:\t{name}\nPPid:\t{parent}\nVmRSS:\t{mb * 1024} kB\n")

    def check(pid, mb=None):
        result = subprocess.check_output([exe], cwd=tmp_path, text=True, timeout=5)
        selected, rss, reads = map(int, result.split())
        assert reads == len(list(proc.iterdir()))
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
    check(5, 400)
    add(7, "game", 200, "/library/steamapps/common/game")
    check(7, 200)
    add(8, "browser", 300, "/app/browser")
    check(8, 300)
    add(9, "tab", 120, "/app/browser", parent=8)
    add(10, "tab", 130, "/app/browser", parent=8)
    check(10, 130)
