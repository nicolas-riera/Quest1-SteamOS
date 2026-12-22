"""The tests and tools also run on Python 3.9 (macOS's CI job), the developer's PC has a newer one. What 3.9 does not have and
was used here by mistake is found on any version."""
import ast
import os
import subprocess

import pytest

from conftest import ROOT


def files():
    r = subprocess.run(["git", "ls-files", "tests/*.py", "installer/*.py"], cwd=ROOT, capture_output=True, text=True)
    if r.returncode == 0 and r.stdout:
        return r.stdout.split()
    return ["%s/%s" % (d, n) for d in ("tests", "installer") for n in sorted(os.listdir(os.path.join(ROOT, d))) if n.endswith(".py")]


@pytest.mark.parametrize("path", files())
def test_python_39(path):
    with open(os.path.join(ROOT, path), encoding="utf-8") as f:
        tree = ast.parse(f.read(), path, feature_version=(3, 9))
    # Path.write_text(newline=) came with 3.10
    bad = [n.lineno for n in ast.walk(tree) if isinstance(n, ast.Call) and isinstance(n.func, ast.Attribute)
           and n.func.attr == "write_text" and any(k.arg == "newline" for k in n.keywords)]
    assert not bad, "%s, line %s: write_text(newline=) needs Python 3.10" % (path, bad)
