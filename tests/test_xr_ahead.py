"""The OpenXR layer that gives a Quest game the head at the time its picture is seen (src/xr-ahead)."""
import json
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
LAYER = json.loads((ROOT / "src/xr-ahead/quest1_head_ahead.json").read_text(encoding="utf-8"))["api_layer"]


def read(path):
    return (ROOT / path).read_text(encoding="utf-8")


def test_the_loader_takes_the_manifest():
    """OpenXR's loader wants the two variables as strings, not as Vulkan's objects: it left the layer out without a word (2026-12-29)."""
    assert isinstance(LAYER["disable_environment"], str)
    assert isinstance(LAYER["enable_environment"], str)


def test_only_a_quest_game_has_it():
    run = read("src/encore/encore-run")
    line = "export %s=1\n" % LAYER["enable_environment"]
    assert line in run
    assert run.index('if [ "$1" != play ]') < run.index(line) < run.index('encore-cli" "$@" &')


def test_built_and_installed_where_the_manifest_says():
    assert LAYER["library_path"].startswith("/usr/local/lib/")
    assert "$D%s " % LAYER["library_path"] in read("tools/build-native.sh")
    assert LAYER["library_path"] in read("device/holo-encore.sh")
