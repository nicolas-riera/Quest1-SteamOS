"""quest1-monado.patch is what the headset builds; src/monado/src is the same files, to read and to test. They must agree."""
import re
from pathlib import Path


def test_the_patch_holds_the_sources(root):
    monado = Path(root) / "src" / "monado"
    patch = (monado / "quest1-monado.patch").read_text(encoding="utf-8")
    sections = {re.match(r"diff --git a/(\S+)", s).group(1): s
                for s in re.split(r"(?m)^(?=diff --git )", patch) if s.startswith("diff")}
    differ = []
    for path in sorted(p for p in (monado / "src").rglob("*") if p.is_file()):
        name = path.relative_to(monado).as_posix()
        section = sections.get(name, "")
        if section and "--- /dev/null" not in section:
            continue  # one of Monado's own files, patched: the patch has only what changes
        text = path.read_text(encoding="utf-8")
        head = "@@ -0,0 +1,%d @@\n" % text.count("\n")
        added = section[section.index(head) + len(head):] if head in section else None
        if added != "".join("+%s\n" % line for line in text.split("\n")[:-1]):
            differ.append(name)
    assert not differ, "not the same in quest1-monado.patch: %s" % ", ".join(differ)
