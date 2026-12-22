"""kernel/lse_emul.c: what a PC can check of it (src/lsetest runs on the headset)."""
import re
from pathlib import Path


def test_every_emulated_access_checks_its_address(root):
    """The address is the program's, the access the kernel's: until 2026-12-22 nothing checked it, and any process could
    read and write the kernel's memory with an atomic instruction."""
    text = (Path(root) / "kernel/lse_emul.c").read_text(encoding="utf-8")
    assert re.search(r"user_range\(.*?\)\s*\{\s*return access_ok\(VERIFY_WRITE, .*untagged_addr\(addr\), bytes\);", text, re.S)
    bodies = re.findall(r"\nstatic int (emulate_\w+)\([^)]*\)\n\{(.*?)\n\}", text, re.S)
    assert [n for n, _ in bodies] == ["emulate_atomic", "emulate_cas", "emulate_casp"]
    for name, body in bodies:
        assert "if (!user_range(addr, " in body, name
        assert body.index("if (!user_range(addr, ") < min(m.start() for m in re.finditer(r"\buser_(load|cmpxchg)", body)), name
