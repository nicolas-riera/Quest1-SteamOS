"""The device scripts run on Holo, which has no `hostname` or `ping` (AGENTS.md section 4): a call to either fails
there ("hostname: command not found" from holo-identity.sh, 2026-12-21)."""
import re
from pathlib import Path

from conftest import ROOT

MISSING = ("hostname", "ping")
CALL = re.compile(r"(?:^|&&|\|\||[;|(`]|\$\()\s*(?:sudo\s+|timeout\s+\S+\s+)?(%s)(?=\s|$)" % "|".join(MISSING))


def test_no_command_holo_lacks():
    bad = []
    for path in sorted((Path(ROOT) / "device").glob("*.sh")):
        for n, line in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
            code = line.split(" #", 1)[0]
            if code.lstrip().startswith("#"):
                continue
            if CALL.search(code):
                bad.append(f"{path.name}:{n}: {line.strip()}")
    assert not bad, "\n".join(bad)
