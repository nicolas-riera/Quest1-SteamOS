#!/usr/bin/env python3
"""Decode the reports of a Steam Frame controller (issue #158, docs/controllers-steam-frame.md).

The layout is the one published by others who connected to a pair over Bluetooth LE: parkerlreed/framepad
(docs/PROTOCOL.md, Apache-2.0) and, for the battery, touch and grab fields, the notes of AirPostall/frame-controller-dongle
(facts only). Nothing here has been run against a controller by this project.

    python3 frame_ble_decode.py < notifications.txt

One notification a line, as hex ("14 08 01 00 ..."), or the hex dump that bluetoothctl prints after "notify on".
It reads only: nothing is ever sent to a controller.
"""

import re
import struct
import sys

SERVICE_UUID = "75c276c3-8f97-20bc-a143-b354244886d4"
REPORT_UUID = "d3d46a35-4394-e9aa-5a43-e7921120aaed"

# Buttons of record 0x14, bit 0 first. Bit 4 (grab fully squeezed) is in one of the two sources only. Bit 7 is called
# "trigger click" by one and a touch flag by the other.
_LEFT = ("dpad_down", "dpad_right", "dpad_left", "dpad_up", "grip", "bumper", "stick", "trigger", "steam", "view")
_RIGHT = ("a", "b", "x", "y", "grip", "bumper", "stick", "trigger", "steam", "menu")


def _int24(data):
    return int.from_bytes(data, "little", signed=True)


def _input(p, hand):
    bits, x, y, grip, trigger = struct.unpack("<HhhBB", p)
    names = _LEFT if hand == "left" else _RIGHT
    return {"buttons": [n for i, n in enumerate(names) if bits >> i & 1], "bits": bits,
            "stick": (x, y), "grip": grip, "trigger": trigger}


def _imu(p, hand):
    # Raw counts: the two sources don't agree on the accelerometer's scale (16384 or 16670 per g) and the gyro's is
    # a guess. The time is in ticks of 16 MHz.
    return {"accel": tuple(_int24(p[i:i + 3]) for i in (0, 3, 6)),
            "gyro": tuple(_int24(p[i:i + 3]) for i in (9, 12, 15)),
            "ticks": struct.unpack_from("<I", p, 18)[0]}


def _clock(p, hand):
    ticks, counter = struct.unpack("<IH", p)
    return {"ticks": ticks, "counter": counter}


def _battery(p, hand):
    _, millivolts = struct.unpack("<BH", p)
    return {"millivolts": millivolts}


# type: (name, length, decoder)
RECORDS = {
    0x03: ("clock", 6, _clock),
    0x14: ("input", 8, _input),
    0x19: ("touch", 14, lambda p, hand: {"levels": tuple(p)}),
    0x1E: ("imu", 22, _imu),
    0x23: ("battery", 3, _battery),
    0x24: ("signal", 1, lambda p, hand: {"dbm": struct.unpack("<b", p)[0]}),
}


def decode(kind, payload, hand="right"):
    """One record. A type not known, or of another length than known, stays raw."""
    name, length, decoder = RECORDS.get(kind, (None, None, None))
    if name is None or len(payload) != length:
        return {"type": "raw", "id": kind, "data": bytes(payload)}
    return dict(decoder(bytes(payload), hand), type=name)


class Stream:
    """The [type][length][payload] records of one controller. A record may be cut between two notifications."""

    def __init__(self, hand="right"):
        self.hand = hand
        self.pending = b""

    def feed(self, data):
        self.pending += bytes(data)
        out = []
        while len(self.pending) >= 2 and len(self.pending) >= 2 + self.pending[1]:
            end = 2 + self.pending[1]
            out.append(decode(self.pending[0], self.pending[2:end], self.hand))
            self.pending = self.pending[end:]
        return out


def parse_hex_line(line):
    """The bytes of a line of hex, or of bluetoothctl's dump (pairs, two spaces, the characters). Else b""."""
    text = re.split(r"(?<=[0-9a-fA-F]{2})\s{2,}", line.strip(), maxsplit=1)[0]
    words = text.split()
    if not words or not all(re.fullmatch(r"[0-9a-fA-F]{2}", w) for w in words):
        return b""
    return bytes(int(w, 16) for w in words)


def main(argv):
    stream = Stream(argv[1] if len(argv) > 1 else "right")
    for line in sys.stdin:
        for record in stream.feed(parse_hex_line(line)):
            print(record)


if __name__ == "__main__":
    main(sys.argv)
