"""q1-hangwatch (src/hangwatch): when it takes the storage for dead and restarts the headset. Its threads: src/hangwatch/test_hangwatch.c."""
import re
import subprocess
from pathlib import Path

import pytest


@pytest.fixture
def storage(root, build_native):
    """What hang_storage_look says after each of `stats`: (reads done, writes done, requests that wait) of the only disk."""
    exe = build_native("""
#include "q1_hangwatch.h"
int main(int argc, char **argv)
{
	struct hang_storage s = {.done = -1};
	double now = 100;
	hang_storage_look(&s, now, 0, 0);
	for (int i = 1; i < argc; i++) {
		long long done = 0, waiting = 0;
		hang_disk(argv[i], &done, &waiting);
		printf("%f\\n", hang_storage_look(&s, now += HANG_INTERVAL_S, done, waiting));
	}
}
""", lang="c", flags=["-I" + str(Path(root) / "src/hangwatch")])

    def look(stats):
        lines = ["%d 0 0 0 %d 0 0 0 %d 0 0" % s for s in stats]
        return [float(x) for x in subprocess.check_output([exe, *lines], text=True, timeout=10).split()]

    return look


def test_a_dead_storage_restarts_the_headset_and_a_slow_one_does_not(root, storage):
    """Requests that wait and nothing done for a minute: the headset stood still until it was switched off by hand (2026-12-27)."""
    assert storage([(5, 5, 0)] * 30)[-1] == 0  # nothing asked for
    assert storage([(5 + i // 6, 5, 9) for i in range(60)])[-1] < 60  # one request in 30 s
    assert max(storage([(5, 5 + i, 200) for i in range(60)])) == 0
    dead = storage([(5, 5, 9)] * 14)
    assert dead[11] < 60 <= dead[12]
    header = (Path(root) / "src/hangwatch/q1_hangwatch.h").read_text(encoding="utf-8")
    assert int(re.search(r"^#define HANG_DEAD_S (\d+)\b", header, re.M)[1]) >= 60  # the driver's own limit for a request is 30 s
    source = (Path(root) / "src/hangwatch/q1_hangwatch.c").read_text(encoding="utf-8")
    loop = source[source.index("for (;;) {"):]
    assert re.search(r"if \(dead >= HANG_DEAD_S\) \{\n(?:\t{3}.*\n)*?\t{3}restart\(\);\n", loop)
    assert re.search(r'open\("/proc/sysrq-trigger", O_WRONLY.*?write\(fd, "b", 1\)', source, re.S)
