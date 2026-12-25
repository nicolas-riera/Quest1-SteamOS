"""How a game of Encore's ends, and what is said of it (docs/quest-games.md, "The end of a game"): encore/quit.h, encore/ending.h,
src/encore/encore-run."""
import os
import signal
import subprocess
import sys
import time
from pathlib import Path

import pytest

from conftest import ROOT

ENCORE = Path(ROOT, "src/encore")
GAMES = Path(ROOT, "src/questgames")
FLAGS = ["-std=c++20", "-pthread", "-I" + str(GAMES / "files/src")]
posix = pytest.mark.skipif(sys.platform != "linux", reason="signals, /proc")


def test_a_game_that_was_asked_to_end_ends_within_two_seconds_unless_it_writes(build_native):
    exe = build_native('#include "encore/quit.h"\n#include <cassert>\n' + r"""
    using namespace std::chrono_literals;
    int main() {
        using encore::ends_as_it_stands;
        assert(!ends_as_it_stands(1700ms, false, 10s, true) && ends_as_it_stands(1800ms, false, 10s, true));
        assert(!ends_as_it_stands(1800ms, true, 0s, true) && !ends_as_it_stands(1800ms, false, 100ms, true) && !ends_as_it_stands(1800ms, false, 10s, false));
        assert(ends_as_it_stands(4s, true, 0s, false));  // before SteamVR's own limit of 5 s
        assert(encore::kQuitLimit < 5s && encore::kKillAfter > encore::kQuitLimit);

        // SteamVR's events: the game's own questions, and the engine's look for a game that does not ask
        encore::HostEvents<int> events;
        int queue[] = {1, 2, 3, 4, 5}, n = 0, limit = 1, told = 0;
        auto poll = [&](int& e) { return n < limit ? (e = queue[n++], 0) : 1; };
        auto seen = [&](int e) { told = told * 10 + e; };
        const long s = 1'000'000'000;
        int e = 0;
        assert(events.next(s, e, 0, poll, seen) == 0 && e == 1 && told == 1);
        assert(events.next(s, e, 0, poll, seen) == 1 && told == 1);
        limit = 3;
        events.look(s + 100'000'000, 0, 0, poll, seen);  // it asked a moment ago: its events are left to it
        assert(n == 1);
        events.look(s + 400'000'000, 0, 0, poll, seen);
        assert(n == 3 && told == 123);
        limit = 4;
        for (int want : {2, 3, 4}) assert(events.next(2 * s, e, 0, poll, seen) == 0 && e == want);  // it gets all, in order
        assert(told == 1234 && events.next(2 * s, e, 0, poll, seen) == 1);  // and each was seen once
    }""", lang="c++", flags=FLAGS)
    subprocess.run([exe], check=True, timeout=10)


@posix
def test_a_game_that_somebody_closed_is_no_failure_and_a_steamvr_that_runs_answers(build_native, tmp_path):
    """2026-12-25: SteamVR killed a game 5 s after its "Quit" and Encore said that SteamVR does not answer, because the game's own log line
    names its OpenXR runtime."""
    exe = build_native('#include "encore/ending.h"\n#include <cassert>\n' + r"""
    int main(int, char** v) {
        using namespace encore;
        const std::string game = "      1653.579 29792 I [OVRPlugin] OpenXR runtime name: Oculus, version 2.19.3\n"
                                 "      1653.580 29792 E [OVRPlugin] OpenXR runtime: x reports no headset\n      1654.0 1 E [Unity] GL_OUT_OF_MEMORY\n";
        const std::string engine = game + "      1700.1 7 E [runtime] SteamVR/OpenXR reports no headset. Connect the headset\n";
        const std::string full = game + "      1700.1 7 W [gles] GL_OUT_OF_MEMORY (x)\n";
        auto is = [](const char* word, std::string_view want) { return word ? want == word : want.empty(); };
        assert(engine_errors(game).empty() && engine_errors(engine).starts_with("      1700.1"));
        assert(is(ending_word({0}, engine), "") && is(ending_word({1, true}, engine), ""));      // it ended well, or Encore ended it
        assert(is(ending_word({137, false, false, true}, game), ""));                             // SteamVR's kill
        assert(is(ending_word({137, false, true, true}, game), "memory"));                        // q1-memguard's
        assert(is(ending_word({1, false, false, true}, game), "stopped") && is(ending_word({134}, full), "memory"));
        assert(is(ending_word({1, false, false, false}, engine), "headset"));
        assert(is(ending_word({1, false, false, true}, engine), "stopped"));                      // never of a SteamVR that runs
        assert(steamvr_runs(v[1]) && !steamvr_runs(std::string(v[1]) + "/none"));
        const auto all = programs(v[1]);
        assert(all.size() == 2);
        for (const auto& p : all) if (p.pid == 12) assert(p.parent == 7 && p.name == "a) b (c");
        assert(!ended_for_memory(0, "/nonexistent") && ended_for_memory(100, v[2]) && !ended_for_memory(300, v[2]));
        // the engine's two processes, and nothing else that encore-cli started
        if (fork() == 0) {
            prctl(PR_SET_NAME, "encore-engine");
            prctl(PR_SET_PDEATHSIG, SIGKILL);  // nothing of a test that was stopped stays
            if (fork() == 0) prctl(PR_SET_PDEATHSIG, SIGKILL), setpgid(0, 0);
            for (;;) pause();
        }
        const pid_t other = fork();
        if (!other) { prctl(PR_SET_PDEATHSIG, SIGKILL); for (;;) pause(); }
        for (;; usleep(10000)) {  // ours alone: another run of this test may be on
            pid_t keeper = 0;
            int games = 0;
            const auto now = programs();
            for (const auto& p : now) if (p.name == "encore-engine" && p.parent == getpid()) keeper = p.pid;
            for (const auto& p : now) games += keeper && p.parent == keeper;
            if (games == 1) break;
        }
        kill_engine(getpid());
        int status;
        assert(wait(&status) != other && WTERMSIG(status) == SIGKILL);
        usleep(300000);
        assert(waitpid(other, &status, WNOHANG) == 0);
        kill(other, SIGKILL);
    }""".replace("int main", "#include <sys/prctl.h>\n#include <sys/wait.h>\n#include <unistd.h>\n    int main", 1), lang="c++", flags=FLAGS)
    for pid, line in ((11, "11 (vrserver) S 1 11 0"), (12, "12 (a) b (c) R 7 12 0")):
        (tmp_path / "proc" / str(pid)).mkdir(parents=True)
        (tmp_path / "proc" / str(pid) / "stat").write_text(line)
    (tmp_path / "proc/self").mkdir()
    (tmp_path / "ended").write_text("5")
    os.utime(tmp_path / "ended", (200, 200))
    subprocess.run([exe, tmp_path / "proc", tmp_path / "ended"], check=True, timeout=20)


@posix
@pytest.mark.parametrize("asked", [False, True])
def test_steamvr_is_told_at_the_end_of_each_start(tmp_path, asked):
    """encore-run, whether the game ended by itself or was asked to: "Up next" taken back, the dashboard open, no flag left."""
    engine = tmp_path / "data/encore/engine/current"
    engine.mkdir(parents=True)
    (tmp_path / "bin").mkdir()
    for path, text in ((engine / "encore-cli", "#!/bin/sh\necho started $QUEST1_VKSHIM_WSI\ntrap 'exit 0' TERM\n[ -z \"$SLOW\" ] || while :; do sleep 0.05; done\nexit 3\n"),
                       (tmp_path / "bin/vrdash", '#!/bin/sh\necho "$*" >>"%s/vrdash"\n' % tmp_path),
                       (tmp_path / "bin/python3", "#!/bin/sh\nsleep 0.3\necho steam.app.7\n")):
        path.write_text(text)
        path.chmod(0o755)
    script = tmp_path / "encore-run"
    script.write_text((ENCORE / "encore-run").read_text(encoding="utf-8").replace("/usr/bin/python3", "python3").replace(
        "export LD_PRELOAD=/opt/hybris/lib/libbionictls.so", "").replace("/etc/quest1/log.conf", str(tmp_path / "log.conf")))
    (tmp_path / "log.conf").write_text("log = off\n")
    (tmp_path / "data/encore/data/logs").mkdir(parents=True)
    (tmp_path / "data/encore/data/logs/a.log").write_text("x")
    env = dict(os.environ, XDG_DATA_HOME=str(tmp_path / "data"), XDG_RUNTIME_DIR=str(tmp_path), PATH="%s:%s" % (tmp_path / "bin", os.environ["PATH"]),
               SLOW="1" if asked else "", QUEST1_VKSHIM_WSI="1")  # Steam's session has it, the game must not (docs/quest-games.md)
    p = subprocess.Popen(["sh", str(script), "play", "10001"], env=env, stdout=subprocess.PIPE, text=True)
    assert p.stdout.readline() == "started\n"
    if asked:
        time.sleep(0.2)
        p.send_signal(signal.SIGTERM)
    assert p.wait(timeout=20) == (0 if asked else 3)
    assert (tmp_path / "vrdash").read_text() == "end steam.app.7\n"
    assert not list(tmp_path.glob("encore-*[!n]"))
    assert not list((tmp_path / "data/encore/data/logs").iterdir())  # with the logs switched off the game's are not kept


def test_the_engine_ends_as_soon_as_steamvr_says_quit():
    """patches/31-quit.patch: both APIs' events pass the same place, and the end begins at STOPPING."""
    patch = (GAMES / "patches/31-quit.patch").read_text(encoding="utf-8")
    added = "\n".join(line[1:] for line in patch.splitlines() if line.startswith("+"))
    assert added.count("next_host_event(") >= 4 and "XR_SESSION_STATE_STOPPING" in added
    cli = (GAMES / "files/src/encore/cli.cpp").read_text(encoding="utf-8")
    play = cli[cli.index("int play("):]
    # SteamVR shows the game's name while Meta is asked, and nothing runs without Meta's yes
    assert play.index("only_start(") < play.index('start_vrdash({"launch"') < play.index('"not-owned"') < play.index("process.spawn(engine")
