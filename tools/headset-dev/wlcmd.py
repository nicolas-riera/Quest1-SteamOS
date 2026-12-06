#!/usr/bin/env python3
"""wlcmd.py: send an Android "DRIVER" private command to the Wi-Fi driver (qcacld-3.0) and print its answer (test tool).

    wlcmd.py GETROAMTRIGGER            read-only commands answer with their value
    wlcmd.py SETROAMTRIGGER -30        set ones change the driver/firmware until the next connection or reboot

The commands are the table in qcacld's wlan_hdd_ioctl.c (hdd_drv_cmds): GETROAMTRIGGER, GETROAMMODE,
GETROAMSCANPERIOD, GETROAMSCANCHANNELS, GETSCANHOMETIME... They go through the (SIOCDEVPRIVATE + 1) ioctl with a
struct hdd_priv_data {u8 *buf; int used_len; int total_len;} as Android's wpa_supplicant sends them.
"""
import ctypes, fcntl, socket, struct, sys

SIOCDEVPRIVATE = 0x89F0
IFACE = b"wlan0"


class PrivData(ctypes.Structure):
    _fields_ = [("buf", ctypes.c_void_p), ("used_len", ctypes.c_int), ("total_len", ctypes.c_int)]


def command(text, size=4096):
    buf = ctypes.create_string_buffer(text.encode() + b"\0", size)
    priv = PrivData(ctypes.addressof(buf), len(text) + 1, size)
    ifr = struct.pack("16sP", IFACE, ctypes.addressof(priv)) + bytes(16)  # struct ifreq: name, ifr_data
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    fcntl.ioctl(s.fileno(), SIOCDEVPRIVATE + 1, bytearray(ifr))
    return buf.value.decode(errors="replace")


if __name__ == "__main__":
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    print(command(" ".join(sys.argv[1:])))
