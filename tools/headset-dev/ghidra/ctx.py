#!/usr/bin/env python3
# Small byte/string/xref helper for the SyncBoss firmware images, to complement Ghidra when a
# literal pool or a data cross-reference needs checking by hand.
#
# Usage: FWBIN=firmware.bin [FWBASE=0x14000] ctx.py <mode> <args...>
#   dump <vaddr> [n]   hex words + raw bytes for n bytes (default 0x40) from vaddr
#   xref <value>       every 32-bit LE word in the image equal to value (and to value|1, thumb)
#   str  <vaddr>       the NUL-terminated string at vaddr
# FWBASE is the image load address (file offset = vaddr - FWBASE): 0x14000 for elk-app.bin, 0 for syncboss.bin.
import os
import sys

BIN = os.environ.get("FWBIN", "firmware.bin")
LOAD = int(os.environ.get("FWBASE", "0x14000"), 0)
data = open(BIN, "rb").read()


def off(v):
    return v - LOAD


def main():
    mode = sys.argv[1]
    if mode == "dump":
        v = int(sys.argv[2], 16)
        n = int(sys.argv[3], 16) if len(sys.argv) > 3 else 0x40
        o = off(v)
        for i in range(0, n, 16):
            row = data[o + i:o + i + 16]
            words = " ".join(f"{int.from_bytes(row[j:j + 4], 'little'):08x}"
                             for j in range(0, 16, 4) if j + 4 <= len(row))
            print(f"{v + i:08x}: {words}   {row.hex()}")
    elif mode == "xref":
        target = int(sys.argv[2], 16)
        for t in (target, target | 1):
            tb = t.to_bytes(4, "little")
            i = 0
            while True:
                i = data.find(tb, i)
                if i < 0:
                    break
                tag = " (thumb)" if t != target else ""
                print(f"word==0x{t:x}{tag} at vaddr 0x{i + LOAD:08x} (fileoff 0x{i:x})")
                i += 1
    elif mode == "str":
        v = int(sys.argv[2], 16)
        o = off(v)
        end = data.find(b"\x00", o)
        print(f"0x{v:x}: {data[o:end]!r}")
    else:
        print(__doc__)


if __name__ == "__main__":
    main()
