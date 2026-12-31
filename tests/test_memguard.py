"""Exercise the real victim selection against a temporary proc tree, without the daemon or signals."""
import os
from pathlib import Path
import re
import shutil
import signal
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
    # (hidden: neither the dashboard nor a keyboard is wanted; src/steamvr-quest1/test_menus_seen.cpp goes through the events)
    assert "DashboardHidden(!seen.Any())" in driver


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
    # room for the file and for nothing else: the game's saves go first
    for free, there in ((1100000, False), (1600000, True)):
        for name, body in (("fallocate", 'touch "$3"'), ("df", "echo Filesystem; echo /dev/x 9 9 %d 9%% /" % free)):
            (tools / name).write_text("#!/bin/sh\n" + body + "\n")
            (tools / name).chmod(0o755)
        assert run("on") == 0 and file.exists() == there and run("off") == 0


@pytest.mark.skipif(not shutil.which("systemd-tmpfiles"), reason="needs systemd-tmpfiles")
def test_a_swap_file_that_a_power_cut_left_goes_at_the_next_start(root, tmp_path):
    setup = (Path(root) / "device/holo-perf.sh").read_text(encoding="utf-8")
    line = re.search(r"^echo '(.*)' > /etc/tmpfiles\.d/quest1-gameswap\.conf$", setup, re.M).group(1)
    file = re.search(r"^F=\$\{Q1_GAMESWAP_FILE:-([^}]*)\}", setup, re.M).group(1)
    conf, left, swap = tmp_path / "etc/tmpfiles.d/quest1-gameswap.conf", tmp_path / file[1:], tmp_path / "var/swap/swapfile"
    for p, text in ((conf, line + "\n"), (left, "x"), (swap, "x")):
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(text)

    def clean(*boot):
        subprocess.run(["systemd-tmpfiles", "--remove", *boot, "--root=%s" % tmp_path, "quest1-gameswap.conf"], timeout=20, check=True)
    clean()
    assert left.exists()  # (not while the headset runs: a game may be on it)
    clean("--boot")
    assert not left.exists() and swap.exists()


def test_the_guard_runs_the_script_that_is_installed(root):
    header = (Path(root) / "src/memguard/q1_webtrim.h").read_text(encoding="utf-8")
    setup = (Path(root) / "device/holo-perf.sh").read_text(encoding="utf-8")
    assert '#define WEBTRIM_SHORT "/usr/local/sbin/quest1-gameswap"' in header and "cat > /usr/local/sbin/quest1-gameswap <<'EOF2'" in setup
    assert '#define WEBTRIM_SHORT_STATE "/run/quest1-gameswap"' in header and "S=${Q1_GAMESWAP_STATE:-/run/quest1-gameswap}" in setup


def test_the_menus_are_woken_by_every_menu_button(root):
    """Beside a game the menus' web UIs stand still, and one that does so opens no dashboard: the driver lets them go on at the press, for
    each kind of controller, and vrdash before it asks for the dashboard (src/memguard/q1_menuhold.h, 2026-12-27)."""
    d = Path(root) / "src/steamvr-quest1"
    for name, button in (("controllers.cpp", "C_SYSTEM_CLICK"), ("wmr.cpp", "C_SYSTEM")):
        text = (d / name).read_text(encoding="utf-8")
        assert re.search(r"if \(c == %s && v != 0\)\s*menuhold_wake\(\);.*?UpdateScalarComponent" % button, text, re.S), name
    vrdash = (d / "vrdash.cpp").read_text(encoding="utf-8")
    assert vrdash.count("ShowDashboard(") == 1 and re.search(r"static void show\(.*?menuhold_wake\(\);\s*ov->ShowDashboard\(key\);", vrdash, re.S)
    assert vrdash.count("\tshow(ov, ") >= 2 and vrdash.count("menuhold_wake();") == 2  # (and one as it starts: they have the time of its waits)


@pytest.mark.skipif(sys.platform == "win32", reason="a shell script and signals")
def test_a_steam_link_wakes_the_menus_first(root, tmp_path):
    """Steam's pages answer the power button's links, and stand still beside a game: no sleep and no power menu then, and a headset taken off
    stayed awake until its battery was empty (found in review, 2026-12-28). The `steam` command wakes them before it hands the link over."""
    header = (Path(root) / "src/memguard/q1_menuhold.h").read_text(encoding="utf-8")
    wake = re.search(r'#define MENUHOLD_WAKE "([^"]+)"', header).group(1)
    session = (Path(root) / "device/holo-steam-session.sh").read_text(encoding="utf-8")
    text = session.split("cat > /usr/local/bin/steam <<'EOF'\n", 1)[1].split("\nEOF\n", 1)[0] + "\n"
    groups = re.findall(r'"(/sys/fs/cgroup/system\.slice)(/\S+/cgroup\.procs)"', header)
    assert text.count(wake) == 1 and len(groups) == 2 and all("$G" + g in text for _, g in groups) and "G=%s\n" % groups[0][0] in text
    mark, script = tmp_path / "run/wake", tmp_path / "steam"
    script.write_text(text.replace(wake, str(mark)).replace(groups[0][0], str(tmp_path / "slice")))
    steam = tmp_path / ".local/share/Steam/steamrtarm64/steam"
    steam.parent.mkdir(parents=True)
    # Steam, as the link gets to it: is the mark there, and do the pages still stand still? (One that was just let go on may be running still, R: the same to us)
    steam.write_text('#!/bin/sh\n[ -e "%s" ] && echo marked\nfor p in $PAGES; do ps -o stat= -p $p | cut -c1 | tr R S; done\necho "$*"\n' % mark)
    steam.chmod(0o755)
    pages = [subprocess.Popen(["sleep", "60"]) for _ in groups]

    def call():
        out = subprocess.run(["sh", str(script), "steam://shortpowerpress"], capture_output=True, text=True, timeout=10,
                             env={"HOME": str(tmp_path), "PATH": "/usr/bin:/bin", "PAGES": " ".join(str(p.pid) for p in pages)})
        assert out.returncode == 0
        return out.stdout.split("\n")[:-1]

    try:
        for page in pages:
            page.send_signal(signal.SIGSTOP)
            os.waitpid(page.pid, os.WUNTRACED)
        link = "-ifrunning steam://shortpowerpress"
        assert call() == ["T", "T", link]  # no session and no such cgroups: the link goes all the same
        mark.parent.mkdir()
        for page, (_, group) in zip(pages, groups):
            procs = tmp_path / "slice" / group[1:]
            procs.parent.mkdir(parents=True)
            procs.write_text("%d\n" % page.pid)
        assert call() == ["marked", "S", "S", link]
    finally:
        for page in pages:
            page.kill()
            page.wait()


def test_every_steam_link_goes_through_the_command_that_wakes_the_menus(root):
    """Whoever hands Steam a steam:// link does it with /usr/local/bin/steam (holo-steam-session.sh), or nothing may answer beside a game."""
    link = re.compile(r"""["'`]steam://|\b(?:\S*steam|xdg-open|exec|"?\$\w+"?)\s+["']?steam://""")
    ours = re.compile(r"""\["(?:/usr/local/bin/)?steam", ["']steam://|(?:^|[\s;&|(])(?:/usr/local/bin/)?steam ["']?steam://|^\s*steam\(["']steam://""")
    for line, good in (('subprocess.run(["steam", "steam://x"])', True), ("exec /usr/local/bin/steam steam://x", True), ('    steam("steam://x")', True),
                       ("/usr/bin/steam steam://x", False), ("xdg-open steam://x", False), ('Popen(["xdg-open", "steam://x"])', False),
                       ('"$S/steamrtarm64/steam" "steam://x"', False)):
        assert link.search(line) and bool(ours.search(line)) == good, line
    callers = []
    for folder in ("device", "src", "installer", "initrd"):
        for path in (Path(root) / folder).rglob("*"):
            if not path.is_file() or path.stat().st_size > 2000000 or path.name.startswith("test_"):
                continue
            for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
                if link.search(line) and not re.match(r"\s*(#|//|\*)", line):
                    assert ours.search(line), "%s goes round the `steam` command: %s" % (path, line.strip())
                    callers.append(path.name)
    assert callers.count("holo-frame-mode.sh") == 3 and callers.count("encore-setup.py") == 2
    # the power button's steam(), which its three calls go through
    assert 'subprocess.Popen(["/usr/local/bin/steam", url]' in (Path(root) / "device/holo-frame-mode.sh").read_text(encoding="utf-8")


def test_the_menus_stand_still_beside_encores_games_too(root):
    """Encore says itself that a game runs (encore-wants-mb), and until 2026-12-28 only a game that Steam starts counted: a Quest game loaded beside
    pages that nobody saw, which took the memory and the CPUs that it wanted."""
    text = (Path(root) / "src/memguard/q1_memguard.c").read_text(encoding="utf-8")
    assert text.index("long wanted = webtrim_wanted(") < text.index("int a_game = wanted > 0;") < text.index("if (wanted <= 0) {")
    assert "menuhold_wanted(loads, hidden," in text and "loads = a_game && menuhold_loads(game_played, t - game_since);" in text and "vrcold(t, a_game, avail_mb);" in text


def test_the_menus_go_on_when_the_guard_ends(root):
    """Nobody else would let them: as it is told to end, and at its next start if it was killed (its unit starts it again)."""
    text = (Path(root) / "src/memguard/q1_memguard.c").read_text(encoding="utf-8")
    assert re.search(r"static void go_on_and_end\(int sig\)\n\{\n\tmenuhold_signal\(SIGCONT\);", text)
    main = text[text.index("int main(void)"):]
    assert "signal(SIGTERM, go_on_and_end);" in main and main.index("\tmenuhold_signal(SIGCONT);") < main.index("for (;;) {")
    unit = (Path(root) / "device/holo-perf.sh").read_text(encoding="utf-8").split("/etc/systemd/system/q1-memguard.service <<")[1].split("\nEOF2\n")[0]
    assert "\nRestart=always\n" in unit


@pytest.fixture
def guard(root, tmp_path, build_native):
    """Runs C code with q1-memguard's own functions, its files in the test's folder."""
    if sys.platform != "linux":
        pytest.skip("inotify, /proc and cgroup files")
    helpers = (Path(root) / "src/memguard/q1_memguard.c").read_text(encoding="utf-8").split("int main(void)")[0]
    last = '#include "q1_webtrim.h"\n'
    assert last in helpers
    helpers = helpers.replace(last, last + """#undef MENUHOLD_WAKE
#define MENUHOLD_WAKE "./user/quest1-menus-wake"
#undef MENUHOLD_WAKE_PANEL
#define MENUHOLD_WAKE_PANEL "./user/quest1-panel-wake"
#undef WEBTRIM_FLAG
#define WEBTRIM_FLAG "./user/quest1-dashboard-hidden"
#undef WEBTRIM_SLICE
#define WEBTRIM_SLICE "./slice/"
#undef NDEBUG
#include <assert.h>
""").replace('"/run/user/1000"', '"./user"')
    (tmp_path / "user").mkdir()
    (tmp_path / "user/quest1-dashboard-hidden").touch()

    def run(code):
        exe = build_native(helpers + "int main(void)\n{\n" + code + "\n}\n", lang="c", flags=["-I" + str(Path(root) / "src/memguard")])
        subprocess.run([exe], cwd=tmp_path, check=True, timeout=30)

    return run


def test_a_panel_wakes_steamvrs_page_alone(guard):
    """SteamVR's page draws "Next up" and the lenses' distance over a game. Beside a game it stood still, so the first stayed over Pistol Whip and the
    second never showed (worn, 2026-12-29). A panel's wake lets that page go on, does not end the menus' pause, and holds a pause back that was due."""
    guard("""
	menus_held = 1;
	assert(!menus_wait(1));
	if (fork() == 0) {
		usleep(100000);
		_exit(close(open(MENUHOLD_WAKE_PANEL, O_WRONLY | O_CREAT, 0644)));
	}
	const double from = now_s();
	assert(!menus_wait(POLL_MS)); // (the menus stay asleep)
	assert(panel_until > from + MENUHOLD_PANEL_S && panel_until < now_s() + MENUHOLD_PANEL_S && access(MENUHOLD_WAKE_PANEL, F_OK) != 0);
	panel_until = 0;
	menus_held = 0;
	close(open(MENUHOLD_WAKE_PANEL, O_WRONLY | O_CREAT, 0644));
	menus_panel(); // one that comes while they go on is remembered too, and its file does not stay
	assert(panel_until > 0 && access(MENUHOLD_WAKE_PANEL, F_OK) != 0);
	return 0;
""")


def test_who_wakes_the_pages_for_their_panels(root):
    text = (Path(root) / "src/memguard/q1_memguard.c").read_text(encoding="utf-8")
    assert "woken || (panel_until && !menus_held)" in text
    assert re.search(r"panel_until = 0;\s*if \(menus_held\)\s*menuhold_signal_to\(MENUHOLD_STEAMVR, MENUHOLD_STEAMVR, SIGSTOP\);", text)
    ipd = (Path(root) / "src/steamvr-quest1/driver_quest1_hmd.cpp").read_text(encoding="utf-8").split("void UpdateIpd()")[1]
    assert ipd.index("menuhold_wake_panel();") < ipd.index("Prop_UserIpdMeters_Float")
    layer = (Path(root) / "src/vklayer-steamvr/quest1_modifier_pose.c").read_text(encoding="utf-8")
    assert re.search(r"if \(menuhold_first_picture\(before, now\)\)\s*menuhold_wake_panel\(\);", layer)
    # the volume's bar is Steam's page's: the buttons' service wakes both, as the menu button does
    header = (Path(root) / "src/memguard/q1_menuhold.h").read_text(encoding="utf-8")
    keys = (Path(root) / "device/holo-audio.sh").read_text(encoding="utf-8")
    mark = re.search(r'#define MENUHOLD_WAKE "([^"]+)"', header).group(1)
    assert 'WAKE = "%s"' % mark in keys
    step = keys.split("def step(key):")[1]
    assert step.index('open(WAKE, "a").close()') < step.index("subprocess.run(")


def test_next_up_is_taken_away_before_its_page_stands_still(guard):
    """Gorilla Tag, worn, 2026-12-29: SteamVR's page was stopped as the game loaded and woken for 6 s at its first picture, with 5 MB of it left in
    memory. "Next up" stayed until the menu was opened. Before that picture Steam's page alone stands still."""
    guard("""
	menus_stop(500, 0, 100, 190);
	assert(menus_held && panel_until == 190 && !game_pictured);
	close(open(MENUHOLD_WAKE_PANEL, O_WRONLY | O_CREAT, 0644)); // the first picture
	menus_panel();
	assert(game_pictured && panel_until > now_s() && panel_until <= now_s() + MENUHOLD_PANEL_S);
	menus_go_on(500);
	assert(!menus_held && !panel_until);
	menus_stop(500, 1, 100, 190);
	assert(menus_held && !panel_until);
	return 0;""")


def test_the_pages_are_not_stopped_while_they_read_themselves_back(root):
    text = (Path(root) / "src/memguard/q1_memguard.c").read_text(encoding="utf-8")
    assert "menuhold_panel_ends(t >= panel_until, t - panel_since, busy[MENUHOLD_STEAMVR])" in text
    assert re.search(r"game_pictured && \(busy\[MENUHOLD_STEAM\] \|\| busy\[MENUHOLD_STEAMVR\]\) && t - woken_at < MENUHOLD_BUSY_MOST_S\)\s*left_alone = t;", text)


def test_a_games_limits_hold_as_soon_as_it_is_short(root):
    """quest1-gameswap's file says that a game needs nearly all the memory there is, but that script is itself read from storage meanwhile."""
    text = (Path(root) / "src/memguard/q1_memguard.c").read_text(encoding="utf-8")
    assert re.search(r"to_short = short_step\(is_short, wanted, avail_mb\);\s*short_asked = to_short;", text)
    assert "GUARD_LIMITS[short_asked || access(WEBTRIM_SHORT_STATE, F_OK) == 0]" in text


def test_only_the_wake_ends_a_look_early(guard):
    """While the menus stand still, any file made or removed in the user's folder made the next look come early, so that the storage's faults were
    taken over less than their 3 s (found in review, 2026-12-28)."""
    guard("""
	menus_held = 1;
	assert(!menus_wait(1)); // (it watches from here on)
	pid_t other = fork();
	if (other == 0)
		for (;;) {
			close(open("./user/other", O_WRONLY | O_CREAT, 0644));
			usleep(10000);
			unlink("./user/other");
		}
	for (int i = 0; i < 3; i++) {
		const double from = now_s();
		assert(!menus_wait(POLL_MS) && now_s() - from >= POLL_MS / 1e3);
	}
	for (int flag = 0; flag < 2; flag++) { // whoever wakes them, or the dashboard that shows
		if (fork() == 0) {
			usleep(100000);
			_exit(flag ? unlink(WEBTRIM_FLAG) : close(open(MENUHOLD_WAKE, O_WRONLY | O_CREAT, 0644)));
		}
		const double from = now_s();
		assert(menus_wait(10000) && now_s() - from < 5);
		unlink(MENUHOLD_WAKE);
	}
	kill(other, SIGKILL);
	return 0;""")


@pytest.mark.skipif(sys.platform != "linux", reason="Linux proc and scheduler APIs")
def test_steamvr_does_not_pay_for_a_shortage_of_long_ago(root, tmp_path, build_native):
    """The daemon's own verdict, step by step with made-up memory. Nothing to end for 20 s, and SteamVR goes; but not hours later, when there is a
    browser to end: 350 MB available, as in any stream, never said that the first time was over."""
    source = (Path(root) / "src/memguard/q1_memguard.c").read_text(encoding="utf-8")
    helpers, main = source.split("int main(void)")
    kept = main[main.index("double low_since = 0"):main.index("for (;;) {")].replace("double ", "static double ").replace("long ", "static long ") \
        .replace("unsigned int ", "static unsigned int ").replace("int nothing_logged", "static int nothing_logged").replace("static static ", "static ")
    verdict = main[main.index("const struct guard_limits *const lim"):main.rindex("\n\t}\n}")]
    exe = build_native(helpers + r"""
    static int browser, ended;
    #define named(name) 4242
    #define pick_victim(mb, comm, size) (browser ? 77 : -1)
    #define kill(pid, sig) (ended = (pid), 0)
    #define fopen(path, mode) NULL
    static int step(double t, long avail_mb)
    {
        static char meminfo[] = "SwapTotal: 4194304 kB\nSwapFree: 4194304 kB\n";
        const double rate = avail_mb < 100 ? 5000 : 20;
        """ + kept + r"""
        (void)win_t, (void)win_f;
        ended = 0;
        n = WINDOW;
        for (int once = 1; once; once = 0) {
            """ + verdict + r"""
        }
        return ended;
    }
    int main(void)
    {
        double t = 1000;
        step(t - .5, 2000);
        for (; t < 1015; t += .5)
            if (step(t, 70)) // nothing to end, for less than 20 s
                return 1;
        for (; t < 8000; t += .5)
            if (step(t, 350)) // a stream
                return 2;
        browser = 1;
        int who = 0;
        for (; !who && t < 8030; t += .5)
            who = step(t, 70);
        if (who != 77)
            return 3;
        browser = 0;
        for (who = 0; !who && t < 8100; t += .5)
            who = step(t, 70);
        return who == 4242 ? 0 : 4; // nothing left, for long: SteamVR
    }
    """, lang="c", flags=["-I" + str(Path(root) / "src/memguard")])
    done = subprocess.run([str(exe)], cwd=tmp_path, capture_output=True, text=True, timeout=30)
    assert done.returncode == 0, done.stderr


def test_what_the_menus_had_is_noted_in_a_child(guard, tmp_path):
    """It reads the map of every page of up to 20 processes, and q1-memguard is real time: the game waited meanwhile (found in review, 2026-12-28)."""
    group = tmp_path / "slice/steam.service/webui"
    group.mkdir(parents=True)
    guard("""
	const pid_t page = fork();
	if (page == 0)
		for (;;)
			pause();
	FILE *f = fopen("./slice/steam.service/webui/cgroup.procs", "w");
	fprintf(f, "%d\\n", page);
	fclose(f);
	menus_stop(500, 1, now_s(), 0);
	assert(menus_held && noter > 0 && noter != getpid());
	const pid_t first = noter;
	while (menus_noting())
		usleep(1000);
	assert(had->what.n > 0 && had->what.pages > 0 && kill(first, 0) != 0);
	menus_go_on(500);
	assert(!menus_held);
	// woken before the child is done: it ends, and the rest does not wait for it
	menus_stop(500, 1, now_s(), 0);
	while (menus_noting())
		usleep(1000);
	noter = fork();
	if (noter == 0)
		for (;;)
			pause();
	const pid_t slow = noter;
	const double from = now_s();
	menus_go_on(500);
	assert(now_s() - from < 1);
	int how;
	assert(waitpid(slow, &how, 0) == slow && WIFSIGNALED(how) && !menus_noting());
	kill(page, SIGKILL);
	return 0;""")
    source = (Path(__file__).parents[1] / "src/memguard/q1_memguard.c").read_text(encoding="utf-8")
    assert "menus_held && !menus_noting() ? MENUHOLD_KEEP_MB" in source  # what is not noted yet stays in memory


def test_a_keyboard_that_a_game_asks_for_wakes_the_menus(root):
    """The keyboard is one of the pages that stand still beside a game: the driver lets them go on at the request and keeps them so until it
    closes (src/steamvr-quest1/menus_seen.h, 2026-12-28)."""
    text = (Path(root) / "src/steamvr-quest1/driver_quest1.cpp").read_text(encoding="utf-8")
    assert re.search(r"== VREvent_KeyboardOpened_Global\)\s*menuhold_wake\(\);", text)
    assert re.search(r"if \(seen\.OnEvent\(e\.eventType\)\)\s*DashboardHidden\(!seen\.Any\(\)\);", text)


def test_every_program_that_opens_the_dashboard_wakes_the_menus_first(root):
    """The dashboard's pages may stand still beside a game (src/memguard/q1_menuhold.h): whoever calls ShowDashboard, now or in a later program,
    lets them go on a few lines before (q1apps did not, 2026-12-28)."""
    callers = {}
    for file in sorted((Path(root) / "src").rglob("*.cpp")) + sorted((Path(root) / "src").rglob("*.h")):
        lines = file.read_text(encoding="utf-8", errors="replace").splitlines()
        for i, line in enumerate(lines):
            if re.search(r"->ShowDashboard\(", line.split("//")[0]):
                callers.setdefault(file.name, []).append(any("menuhold_wake();" in x for x in lines[max(0, i - 6):i]))
    assert {"q1apps.cpp", "q1desktop.cpp", "vrdash.cpp"} <= set(callers)
    assert all(all(woken) for woken in callers.values()), callers
    desktop = (Path(root) / "src/q1desktop/q1desktop.cpp").read_text(encoding="utf-8")  # Q1D_SHOW=0 opens none
    assert re.search(r'getenv\("Q1D_SHOW"\) != \'0\'\) \{\s*menuhold_wake\(\);[^}]*ShowDashboard\(key\);\s*\}', desktop)


def test_a_long_press_opens_the_dashboard_for_the_power_menu(root):
    """Steam draws its power menu in the dashboard and does not open that: over a game a long press showed nothing (worn, 2026-12-28)."""
    text = (Path(root) / "device/holo-frame-mode.sh").read_text(encoding="utf-8")
    menu = text[text.index("def power_menu():"):text.index("def idle_settings():")]
    assert menu.index('"/usr/local/bin/vrdash", "steam"') < menu.index('steam("steam://longpowerpress")')
    assert re.search(r"now - down >= LONG:\s*power_menu\(\)", text) and text.count('steam("steam://longpowerpress")') == 1
