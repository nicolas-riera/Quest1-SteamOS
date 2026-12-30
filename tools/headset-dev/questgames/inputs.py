#!/usr/bin/env python3
"""inputs.py FILE: what a Quest game receives from the controllers, from the engine's own record (docs/quest-games.md, "The controllers of a game").

The record is made by the engine with VENTURE_AV_TELEMETRY=FILE in its environment (a drop-in of steam.service for a game started from Steam), a line a
quarter of a second for each hand. Says for each hand how many poses came with a position that counts, and which buttons were seen; exits 1 if a hand has
no position, or if there is no hand at all. A picture of the game does not show it: Pistol Whip ran at 71 a second and drew no controllers (2026-12-27).
"""
import collections
import json
import sys

XR_POSITION = 0x2 | 0x8  # XR_SPACE_LOCATION_POSITION_VALID_BIT, _TRACKED_BIT
VRAPI_POSITION = 0x2 | 0x8  # VRAPI_TRACKING_STATUS_POSITION_TRACKED, _VALID


def read(lines):
    """{hand: [poses, poses with a position, buttons seen]}"""
    hands = collections.defaultdict(lambda: [0, 0, 0])
    for line in lines:
        try:
            e = json.loads(line)
        except ValueError:
            continue  # (the last line of a game that was ended)
        if e.get("kind") == "controller_pose":
            h = hands[e["hand"].rsplit("/", 1)[-1]]
            vrapi = e.get("api") == "vrapi"
            status, wanted = (e.get("tracking_status", 0), VRAPI_POSITION) if vrapi else (e.get("flags", 0), XR_POSITION)
            h[0] += 1
            h[1] += status & wanted == wanted
        elif e.get("kind") == "controller_state":
            hands[e["hand"].rsplit("/", 1)[-1]][2] |= e.get("buttons") or 0
    return dict(hands)


def good(hands):
    # (the first poses of a start come before SteamVR has the controller)
    return set(hands) >= {"left", "right"} and all(n and placed >= n * 0.9 for n, placed, _ in hands.values())


def main():
    with open(sys.argv[1], encoding="utf-8", errors="replace") as f:
        hands = read(f)
    for hand, (n, placed, buttons) in sorted(hands.items()):
        print("%-6s %d poses, %d with a position, buttons seen %#x" % (hand, n, placed, buttons))
    if not good(hands):
        print("NOT GOOD: a game that looks at the position has no controllers")
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
