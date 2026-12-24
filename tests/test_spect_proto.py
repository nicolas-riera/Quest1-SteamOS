"""The spectator's protocol is one file in two places: Monado's sources and the encoder's library are built apart."""
import os

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def read(*p):
    with open(os.path.join(ROOT, *p), "rb") as f:
        return f.read()


def test_the_two_copies_are_the_same():
    a = read("src", "monado", "src", "xrt", "compositor", "main", "quest1_spect_proto.h")
    assert a == read("src", "v4l2shim", "quest1_spect_proto.h")
    assert b"SPECT_SOCKET" in a
