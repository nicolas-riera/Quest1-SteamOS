"""tools/ci/steamui_check.py: which hooks of device/q1-steamui-patch.py a Steam client's scripts still have, on made-up scripts."""
import importlib.util
from pathlib import Path

import pytest

from conftest import ROOT

@pytest.fixture
def check():
    spec = importlib.util.spec_from_file_location("steamui_check", Path(ROOT) / "tools" / "ci" / "steamui_check.py")
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    return m


def scripts(m, without=""):
    """Each name in a script of its own"""
    return [b"x." + w.encode() + b"()" for words in m.SCRIPTS_SAY.values() for w in words if w != without]


def test_every_hook_is_found(check):
    m = check.service()
    found = check.check(m, scripts(m))
    assert set(found) == {*m.PARTS, "the tool that Windows games run with", "what Linux games need"} and not any(found.values())


def test_what_is_gone_is_said_for_its_patch_alone(check):
    m = check.service()
    found = check.check(m, scripts(m, "ControllerKeyboardSendText"))
    assert {k for k, v in found.items() if v} == {m.PARTS[1]} and "ControllerKeyboardSendText" in found[m.PARTS[1]]


def test_the_names_are_those_of_the_patch(check):
    """A patch hung on something else than what is looked for here would pass every day."""
    m = check.service()
    code = m.PATCH + m.COMPAT + m.THUNKS + m.NOTICE
    for words in m.SCRIPTS_SAY.values():
        for w in words:
            assert w in code, w


def test_the_manifest(check):
    text = """"linuxarm64"
{
\t"version"\t\t"1797911173"
\t"steamui_websrc_sounds_all"
\t{
\t\t"file"\t\t"b.zip.2"
\t}
\t"steamui_websrc_all"
\t{
\t\t"file"\t\t"steamui_websrc_all.zip.1"
\t\t"size"\t\t"43484619"
\t\t"sha2"\t\t"cb98"
\t}
}"""
    assert check.package(text) == ("1797911173", "steamui_websrc_all.zip.1", "cb98")
    with pytest.raises(ValueError):
        check.package('"linuxarm64" { "version" "1" }')
