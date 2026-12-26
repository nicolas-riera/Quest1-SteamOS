#!/usr/bin/env python3
"""The PS VR2 app's two controller models, from the user's own copy, made to move with our Sense controllers (wmr.cpp), which
SteamVR has as Touch ones: the parts follow PlayStation names there (/input/l2, /input/square...), and the Touch's here.

    sensemodel.py FROM TO       FROM: the app's SteamVR_Plug-In/resources/rendermodels
                                TO: a folder, whose two folders then go into the headset's /home/steamos/rendermodels

The models are Sony's: never in this repository nor in a release."""
import json
import os
import shutil
import sys

NAMES = ("playstation_vr2_sense_left", "playstation_vr2_sense_right")
INPUTS = {"l2": "trigger", "r2": "trigger", "l1": "grip", "r1": "grip", "left_stick": "joystick", "right_stick": "joystick",
          "left_ps": "system", "right_ps": "system", "square": "x", "triangle": "y", "cross": "a", "circle": "b", "create": "menu"}


def ours(path):
    """/input/square/click -> /input/x/click; what has no other name stays."""
    parts = path.split("/")
    if len(parts) > 2 and parts[1] == "input":
        parts[2] = INPUTS.get(parts[2], parts[2])
    return "/".join(parts)


def adapt(model):
    for part in model["components"].values():
        motion = part.get("motion", {})
        for key in motion:
            if key.endswith("_path"):
                motion[key] = ours(motion[key])
    return model


def main(source, target):
    for name in NAMES:
        with open(os.path.join(source, name, name + ".json"), encoding="utf-8-sig") as f:
            model = adapt(json.load(f))
        new = os.path.join(target, name + ".new")
        shutil.rmtree(new, ignore_errors=True)
        shutil.copytree(os.path.join(source, name), new)
        with open(os.path.join(new, name + ".json"), "w", encoding="utf-8", newline="\n") as f:
            json.dump(model, f, indent=1)
        shutil.rmtree(os.path.join(target, name), ignore_errors=True)
        os.rename(new, os.path.join(target, name))


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    main(sys.argv[1], sys.argv[2])
