"""The decoder of the Steam Frame controllers' reports (tools/headset-dev/frame_ble_decode.py), on made-up bytes."""

import os
import struct
import sys
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "tools", "headset-dev"))
import frame_ble_decode as fb  # noqa: E402


def record(kind, payload):
    return bytes([kind, len(payload)]) + payload


INPUT = record(0x14, struct.pack("<HhhBB", 0x0101, -32767, 100, 7, 255))


class FrameBle(unittest.TestCase):
    def test_input_names_depend_on_the_hand(self):
        right, = fb.Stream("right").feed(INPUT)
        left, = fb.Stream("left").feed(INPUT)
        self.assertEqual(right["buttons"], ["a", "steam"])
        self.assertEqual(left["buttons"], ["dpad_down", "steam"])
        self.assertEqual(right["stick"], (-32767, 100))
        self.assertEqual((right["grip"], right["trigger"]), (7, 255))

    def test_imu_is_signed_24_bit(self):
        payload = b"".join(v.to_bytes(3, "little", signed=True) for v in (-16384, 1, 2, -3, 4, 8388607))
        imu, = fb.Stream().feed(record(0x1E, payload + struct.pack("<I", 0xFFFFFFF0)))
        self.assertEqual(imu["accel"], (-16384, 1, 2))
        self.assertEqual(imu["gyro"], (-3, 4, 8388607))
        self.assertEqual(imu["ticks"], 0xFFFFFFF0)

    def test_battery_clock_signal(self):
        data = record(0x23, struct.pack("<BH", 0, 1380)) + record(0x03, struct.pack("<IH", 16000000, 9))
        battery, clock, signal = fb.Stream().feed(data + record(0x24, struct.pack("<b", -40)))
        self.assertEqual(battery["millivolts"], 1380)
        self.assertEqual((clock["ticks"], clock["counter"]), (16000000, 9))
        self.assertEqual(signal["dbm"], -40)

    def test_a_record_cut_between_two_notifications(self):
        stream = fb.Stream()
        for cut in (1, 2, 5):
            self.assertEqual(stream.feed(INPUT[:cut]), [])
            whole, = stream.feed(INPUT[cut:])
            self.assertEqual(whole["type"], "input")

    def test_unknown_type_and_length_stay_raw(self):
        unknown, short = fb.Stream().feed(record(0x09, b"abc") + record(0x14, b"ab"))
        self.assertEqual((unknown["type"], unknown["id"], unknown["data"]), ("raw", 9, b"abc"))
        self.assertEqual(short["type"], "raw")

    def test_hex_lines(self):
        self.assertEqual(fb.parse_hex_line("  14 02 ab CD                    ....\n"), b"\x14\x02\xab\xcd")
        self.assertEqual(fb.parse_hex_line("14 02"), b"\x14\x02")
        self.assertEqual(fb.parse_hex_line("[CHG] Attribute /org/bluez/hci0 Value:"), b"")
        self.assertEqual(fb.parse_hex_line(""), b"")


if __name__ == "__main__":
    unittest.main()
