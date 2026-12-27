"""A script that a workflow starts by its name needs the execute bit in git: a checkout on Windows does not show that it is missing, and
the job ends with "Permission denied" (full-image.yml, 2026-12-27)."""
import re
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
STARTED = re.compile(r"(?:^|[|;&(]|\brun:|\bsudo)\s*(?:env\s+)?(?:[A-Z_0-9]+=\S+\s+)*((?:tools|app|device|installer)/[\w/.-]+\.(?:sh|py))\b", re.M)


def started(text):
    return set(STARTED.findall(re.sub(r"^\s*#.*$", "", text, flags=re.M)))


def test_what_a_workflow_starts_is_executable():
    r = subprocess.run(["git", "ls-files", "-s", "--", "*.sh", "*.py"], cwd=ROOT, capture_output=True, text=True, timeout=60)
    mode = {line.split("\t")[1]: line.split()[0] for line in r.stdout.splitlines()}
    if not mode:
        import pytest
        pytest.skip("not a git checkout")
    found = {s for w in (ROOT / ".github/workflows").glob("*.yml") for s in started(w.read_text(encoding="utf-8"))}
    assert {"tools/ci/test_version.sh", "tools/ci/arm_setup.sh", "tools/vm/scenarios.sh"} <= found
    assert not sorted(s for s in found if mode.get(s) != "100755")


def test_how_a_script_is_started():
    text = "run: tools/a.sh x\n          sudo env CUTS=3 tools/b.sh\n  sh tools/c.sh\n - 'tools/d.sh'\n  # tools/e.sh\n  python3 tools/f.py\n"
    assert started(text) == {"tools/a.sh", "tools/b.sh"}
