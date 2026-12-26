"""src/steamvr-quest1/sensemodel.py on made-up models: the parts follow our inputs, the rest is as it was."""
import importlib.util
import json
from pathlib import Path

SCRIPT = Path(__file__).resolve().parent.parent / "src" / "steamvr-quest1" / "sensemodel.py"
spec = importlib.util.spec_from_file_location("sensemodel", SCRIPT)
sensemodel = importlib.util.module_from_spec(spec)
spec.loader.exec_module(sensemodel)


def test_models_follow_our_inputs(tmp_path):
    source, target = tmp_path / "app", tmp_path / "ours"
    target.mkdir()
    for name in sensemodel.NAMES:
        (source / name).mkdir(parents=True)
        (source / name / "shell.obj").write_text("v 0 0 0\n")
        parts = {"shell": {"filename": "shell.obj"}, "trigger": {"motion": {"type": "rotate", "trigger_path": "/input/l2"}},
                 "button_a": {"motion": {"pressed_path": "/input/square/click", "axis": [0, 1, 0]}},
                 "thumbstick": {"motion": {"component_path": "/input/right_stick"}},
                 "button_option": {"motion": {"pressed_path": "/input/options/click"}}}
        (source / name / (name + ".json")).write_text(json.dumps({"components": parts}), encoding="utf-8-sig")
    for _ in range(2):  # the second time over the first
        sensemodel.main(str(source), str(target))
    assert sorted(p.name for p in target.iterdir()) == sorted(sensemodel.NAMES)
    for name in sensemodel.NAMES:
        parts = json.loads((target / name / (name + ".json")).read_text(encoding="utf-8"))["components"]
        assert parts["trigger"]["motion"] == {"type": "rotate", "trigger_path": "/input/trigger"}
        assert parts["button_a"]["motion"] == {"pressed_path": "/input/x/click", "axis": [0, 1, 0]}
        assert parts["thumbstick"]["motion"]["component_path"] == "/input/joystick"
        assert parts["button_option"]["motion"]["pressed_path"] == "/input/options/click"
        assert (target / name / "shell.obj").read_text() == "v 0 0 0\n"
