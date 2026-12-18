"""Shell scripts under `set -e`: no function may end on a test joined by `&&` (`[ -f x ] && cmd`).

A false test there is not an error for `set -e`, but it becomes the function's return status, and the call of the
function is: the script stops without a word. On 2026-12-18 the first full-image CI run (issue #119) built an image
without our files: holo-audio.sh's install_denoise ended on `[ -f default-nodes ] && sed ...` in a loop, the file does
not exist on a fresh image, and install-image.sh stopped there. The development headset had the file, so it never
showed. Write `if [ ... ]; then ...; fi` instead.
"""
import re
from pathlib import Path

from conftest import ROOT

FUNC = re.compile(r"^\s*[A-Za-z_][A-Za-z0-9_]*\s*\(\)\s*\{\s*(#.*)?$")
TEST_AND = re.compile(r"^(!\s*)?(\[\[?\s|test\s).*&&")


def scripts():
    root = Path(ROOT)
    for p in sorted(list(root.glob("device/*.sh")) + list(root.glob("tools/*.sh")) + list(root.glob("tools/*/*.sh"))):
        text = p.read_text(encoding="utf-8")
        if re.search(r"^\s*set -[a-z]*e", text, re.M):
            yield p, text


def last_statements(text):
    """(line number, last statement) of each function: the line before its closing brace, or before the `done` /
    `fi` that closes its last loop or if (that compound command's status is its last command's)."""
    lines = text.split("\n")
    depth = None
    for i, line in enumerate(lines):
        if depth is None:
            if FUNC.match(line):
                depth = i
            continue
        if line.strip() == "}" and not line.startswith((" ", "\t\t")):
            j = i - 1
            while j > depth and (not lines[j].strip() or lines[j].strip().startswith("#")):
                j -= 1
            if lines[j].strip() in ("done", "fi"):
                j -= 1
                while j > depth and (not lines[j].strip() or lines[j].strip().startswith("#")):
                    j -= 1
            yield j + 1, lines[j].strip()
            depth = None


def offenders(text):
    return [(n, s) for n, s in last_statements(text) if TEST_AND.match(s) and "||" not in s]


def test_checker_finds_the_ci_case():
    bad = 'set -e\nf() {\n\tfor x in /none; do\n\t\t[ -f "$x" ] && echo y\n\tdone\n}\nf\n'
    assert offenders(bad) == [(4, '[ -f "$x" ] && echo y')]
    good = 'set -e\nf() {\n\tif [ -f "$x" ]; then\n\t\techo y\n\tfi\n}\ng() {\n\ta && b\n}\n'
    assert offenders(good) == []


def test_no_function_ends_on_a_test_and():
    found = []
    for p, text in scripts():
        found += ["%s:%d: %s" % (p.relative_to(ROOT).as_posix(), n, s) for n, s in offenders(text)]
    assert not found, "a false test ends the script under set -e:\n" + "\n".join(found)
