#!/usr/bin/env python3
"""dotnet_names.py FOLDER LIBRARY OUT.dll: a library that has the names of another one, for a game that needs no more of it (docs/pc-games.md).

  python3 -I dotnet_names.py .../common/SomeGame Microsoft.Xna.Framework.Content.Pipeline /tmp/Microsoft.Xna.Framework.Content.Pipeline.dll

A .NET file with x86 code in it ("mixed", dotnet_scan.py) cannot be loaded on arm64. Some games carry one that only their developer used, and still have types
made from its types: Terraria goes through all of its own as it starts, and ended there (2026-12-30). OUT has each type and member of LIBRARY that the
game's own .NET files name, and nothing of LIBRARY but its name and public key. An object can be made; any other method throws NotSupportedException.

What is written is a .NET file (ECMA-335, II.22 to II.25), by hand: there is no C# compiler on the headset.
"""
import os
import re
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import dotnet_scan  # noqa: E402

VALUETYPE, CLASS, VAR, ARRAY, GENERICINST, FNPTR, SZARRAY, MVAR = 0x11, 0x12, 0x13, 0x14, 0x15, 0x1b, 0x1d, 0x1e
TYPEDEF, TYPEREF, TYPESPEC = 0, 1, 2  # the tags of a "TypeDefOrRef"
TYPEDEF_PUBLIC, NESTED_PUBLIC, SEQUENTIAL, SEALED, INTERFACE, ABSTRACT = 1, 2, 8, 0x100, 0x20, 0x80
PUBLIC, STATIC, VIRTUAL, HIDE_BY_SIG, NEW_SLOT, METHOD_ABSTRACT, SPECIAL = 6, 0x10, 0x40, 0x80, 0x100, 0x400, 0x1800


class Unknown(Exception):
    """A type of the game's own in what it wants of the library: there is no name for it from there."""


def packed(n):
    return bytes([n]) if n < 0x80 else struct.pack(">H", n | 0x8000) if n < 0x4000 else struct.pack(">I", n | 0xc0000000)


class Signature:
    """Reads a signature; copy() gives it back with each type that it names turned by translate(tag and row, VALUETYPE, CLASS or None, generic arguments)."""

    def __init__(self, blob, translate):
        self.b, self.o, self.translate = blob, 0, translate

    def byte(self):
        self.o += 1
        return self.b[self.o - 1]

    def number(self):
        first = self.byte()
        if first < 0x80:
            return first
        if first < 0xc0:
            return (first & 0x3f) << 8 | self.byte()
        return (first & 0x1f) << 24 | self.byte() << 16 | self.byte() << 8 | self.byte()

    def type(self):
        e = self.byte()
        out = bytes([e])
        if e in (VALUETYPE, CLASS):
            return out + packed(self.translate(self.number(), e, 0))
        if e in (0x1f, 0x20):  # a modifier, and the type that has it
            return out + packed(self.translate(self.number(), None, 0)) + self.type()
        if e in (0x0f, 0x10, SZARRAY, 0x45, 0x41):  # a pointer to, a reference to, an array of ...
            return out + self.type()
        if e in (VAR, MVAR):
            return out + packed(self.number())
        if e == GENERICINST:
            kind, of = self.byte(), self.number()
            count = self.number()
            return out + bytes([kind]) + packed(self.translate(of, kind, count)) + packed(count) + b"".join(self.type() for _ in range(count))
        if e == ARRAY:
            out += self.type() + packed(self.number())
            for _ in range(2):
                count = self.number()
                out += packed(count) + b"".join(packed(self.number()) for _ in range(count))
            return out
        if e == FNPTR:
            return out + self.method()
        return out

    def method(self):
        self.convention = self.byte()
        out = bytes([self.convention])
        self.generic = self.number() if self.convention & 0x10 else 0
        if self.convention & 0x10:
            out += packed(self.generic)
        self.count = self.number()
        out += packed(self.count) + self.type()
        return out + b"".join(self.type() for _ in range(self.count))

    def copy(self):
        first = self.b[0] & 0x0f
        if first == 6:  # a field
            self.o = 1
            return b"\6" + self.type()
        if first in (7, 10):  # locals, or the arguments of a generic method
            self.o = 1
            count = self.number()
            return self.b[:1] + packed(count) + b"".join(self.type() for _ in range(count))
        return self.method()


def blob(image, o):
    o += image.blobs
    first = image.d[o]
    if first < 0x80:
        size, o = first, o + 1
    elif first < 0xc0:
        size, o = (first & 0x3f) << 8 | image.d[o + 1], o + 2
    else:
        size, o = struct.unpack_from(">I", image.d, o)[0] & 0x1fffffff, o + 4
    return image.d[o:o + size]


class Heap:
    def __init__(self):
        self.data, self.at = b"\0", {b"": 0}

    def add(self, item, stored):
        if item not in self.at:
            self.at[item] = len(self.data)
            self.data += stored
        return self.at[item]

    def text(self, s):
        return self.add(s.encode(), s.encode() + b"\0") if s else 0

    def blob(self, b):
        return self.add(bytes(b), packed(len(b)) + bytes(b)) if b else 0


class Library:
    """What the games' files name of one library, and the file with it."""

    def __init__(self, name, version, key):
        self.name, self.version, self.key = name, version, key
        self.types = {}  # (outer types' names..., own) with the name as "namespace\0name": {kind, methods, fields}
        self.others = {}  # another library's (name, version..., key): its number; and its types' numbers
        self.other_types, self.specs = {}, {}
        self.names, self.blobs = Heap(), Heap()

    def type(self, path):
        for i in range(1, len(path)):
            self.type(path[:i])
        return self.types.setdefault(path, {"kind": "class", "methods": {}, "fields": {}, "generic": int((re.search(r"`(\d+)$", path[-1]) or [0, 0])[1])})

    def other(self, identity, path):
        """A type of another library, as a number and its tag."""
        library = self.others.setdefault(identity, len(self.others) + 1)
        for i in range(1, len(path) + 1):
            scope = library << 2 | 2 if i == 1 else self.other_types[identity, path[:i - 1]] << 2 | 3
            if (identity, path[:i]) not in self.other_types:
                self.other_types[identity, path[:i]] = len(self.other_types) + 1
                self.other_types[len(self.other_types) // 2 + 0.5 if False else ("row", self.other_types[identity, path[:i]])] = None
                self.rows_ref.append((scope, path[i - 1]))
        return self.other_types[identity, path] << 2 | TYPEREF
