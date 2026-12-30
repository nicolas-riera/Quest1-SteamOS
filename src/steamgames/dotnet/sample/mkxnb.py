#!/usr/bin/env python3
"""mkxnb.py OUT: a texture of bricks in XNA's content format (XNB 5, for Windows, HiDef, not compressed), made here."""
import struct
import sys

SIZE = 32
READER = ("Microsoft.Xna.Framework.Content.Texture2DReader, Microsoft.Xna.Framework.Graphics, Version=4.0.0.0, Culture=neutral, "
          "PublicKeyToken=842cf8be1de50553").encode()


def number(n):
    return bytes([n]) if n < 128 else bytes([n & 127 | 128]) + number(n >> 7)


pixels = b"".join(bytes((200, 200, 200, 255) if y % 16 == 0 or (x + y // 16 * 8) % 16 == 0 else (150 + x % 16, 70, 50, 255))
                  for y in range(SIZE) for x in range(SIZE))
# one reader and its version, no shared resource, an object of the first reader: format Color, size, one level
body = number(1) + number(len(READER)) + READER + struct.pack("<i", 0) + number(0) + number(1) + \
    struct.pack("<iiiii", 0, SIZE, SIZE, 1, len(pixels)) + pixels
with open(sys.argv[1], "wb") as f:
    f.write(b"XNBw\5\1" + struct.pack("<I", len(body) + 10) + body)
