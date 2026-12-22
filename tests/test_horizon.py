"""tools/headset-dev/horizon.py: the time a stream's PC allows for a picture, read from its header on the network."""
import importlib.util
import struct
from pathlib import Path

spec = importlib.util.spec_from_file_location("horizon", Path(__file__).parents[1] / "tools/headset-dev/horizon.py")
horizon = importlib.util.module_from_spec(spec)
spec.loader.exec_module(horizon)


def packet(kind, number, t, seen, options=0):
    ip = bytes([0x45 + options]) + bytes(8) + b"\x11" + bytes(10 + 4 * options)
    data = struct.pack("<I", t) + bytes(0xfc) + struct.pack("<I", seen) + bytes(100)
    return bytes(14) + ip + bytes(8) + bytes(8) + bytes(kind) + struct.pack("<HHH", number, len(data), 0) + data


def test_reads_the_header_of_a_picture():
    t, seen = 2**32 - 10000, 54000  # the PC's clock wraps between the two
    for options in (0, 2):
        assert horizon.header(packet((5, 2), 4711, t, seen, options)) == (4711, t, seen)
    assert horizon.signed(seen - t) == 64000


def test_leaves_everything_else():
    assert horizon.header(packet((5, 3), 1, 1, 2)) is None  # a picture's data
    assert horizon.header(packet((5, 2), 1, 1, 2)[:200]) is None  # cut short
    tcp = bytearray(packet((5, 2), 1, 1, 2))
    tcp[23] = 6
    assert horizon.header(bytes(tcp)) is None
    assert horizon.header(b"") is None
