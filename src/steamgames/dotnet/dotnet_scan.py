#!/usr/bin/env python3
"""dotnet_scan.py FOLDER...: can a Windows .NET game (XNA and the like) run on an arm64 Mono, without its x86 code being translated? (docs/pc-games.md)

  python3 -I dotnet_scan.py ~/.local/share/Steam/steamapps/common/SomeGame

Reads the game's files, runs and changes nothing. For each .NET file, those carried inside another one too: whether it is IL alone or holds x86 code
("mixed": no arm64 runtime can load it), and the native libraries that it calls. Of these, Windows' own are in Wine for arm64; one that the
game brings is x86 and needs an arm64 one in its place.
"""
import os
import re
import struct
import sys

MACHINES = {0x14c: "x86", 0x8664: "x86-64", 0xaa64: "arm64"}
# coded indexes: tag bits, and the tables they point into (ECMA-335, II.24.2.6)
CODED = {
    "TypeDefOrRef": (2, (2, 1, 27)), "HasConstant": (2, (4, 8, 23)), "HasFieldMarshal": (1, (4, 8)), "HasDeclSecurity": (2, (2, 6, 32)),
    "HasCustomAttribute": (5, (6, 4, 1, 2, 8, 9, 10, 0, 14, 23, 20, 17, 26, 27, 32, 35, 38, 39, 40, 42, 44, 43)),
    "MemberRefParent": (3, (2, 1, 26, 6, 27)), "HasSemantics": (1, (20, 23)), "MethodDefOrRef": (1, (6, 10)), "MemberForwarded": (1, (4, 6)),
    "Implementation": (2, (38, 35, 39)), "CustomAttributeType": (3, (6, 10)), "ResolutionScope": (2, (0, 26, 35, 1)), "TypeOrMethodDef": (1, (2, 6)),
}
# a column: 2 or 4 bytes, S(tring) G(uid) B(lob), "T<table>", or a coded index (II.22)
TABLES = {
    0: (2, "S", "G", "G", "G"), 1: ("ResolutionScope", "S", "S"), 2: (4, "S", "S", "TypeDefOrRef", "T4", "T6"), 3: ("T4",), 4: (2, "S", "B"),
    5: ("T6",), 6: (4, 2, 2, "S", "B", "T8"), 7: ("T8",), 8: (2, 2, "S"), 9: ("T2", "TypeDefOrRef"), 10: ("MemberRefParent", "S", "B"),
    11: (2, "HasConstant", "B"), 12: ("HasCustomAttribute", "CustomAttributeType", "B"), 13: ("HasFieldMarshal", "B"), 14: (2, "HasDeclSecurity", "B"),
    15: (2, 4, "T2"), 16: (4, "T4"), 17: ("B",), 18: ("T2", "T20"), 19: ("T20",), 20: (2, "S", "TypeDefOrRef"), 21: ("T2", "T23"), 22: ("T23",),
    23: (2, "S", "B"), 24: (2, "T6", "HasSemantics"), 25: ("T2", "MethodDefOrRef", "MethodDefOrRef"), 26: ("S",), 27: ("B",),
    28: (2, "MemberForwarded", "S", "T26"), 29: (4, "T4"), 30: (4, 4), 31: (4,), 32: (4, 2, 2, 2, 2, 4, "B", "S", "S"), 33: (4,), 34: (4, 4, 4),
    35: (2, 2, 2, 2, 4, "B", "S", "S", "B"), 36: (4, "T35"), 37: (4, 4, 4, "T35"), 38: (4, "S", "B"), 39: (4, 4, "S", "S", "Implementation"),
    40: (4, 4, "S", "Implementation"),
}
# the native libraries of Wine-Mono's own XNA (FNA), which it has for arm64
XNA = {"fna3d", "sdl3", "sdl2", "faudio", "theorafile"}
# x86 code that a game may carry along and never needs as it runs: XNA's makers of content, for the developer's PC
BUILD_TIME = "microsoft.xna.framework.content.pipeline"


class Image:
    """A PE file: machine, and for a .NET one what its metadata says."""

    def __init__(self, data):
        self.d = data
        self.dotnet = False
        if data[:2] != b"MZ":
            raise ValueError("not a PE file")
        pe = self.u32(0x3c)
        if data[pe:pe + 4] != b"PE\0\0":
            raise ValueError("not a PE file")
        self.machine, sections = struct.unpack_from("<HH", data, pe + 4)
        opt = pe + 24
        plus = self.u16(opt) == 0x20b
        first = opt + self.u16(pe + 20)
        self.sections = [struct.unpack_from("<IIII", data, first + 40 * i + 8) for i in range(sections)]
        self.directories = opt + (112 if plus else 96)
        clr = self.u32(self.directories + 14 * 8) if self.u32(self.directories - 4) > 14 else 0
        if clr:
            self.dotnet = True
            self.metadata(self.at(clr))

    def u16(self, o):
        return struct.unpack_from("<H", self.d, o)[0]

    def u32(self, o):
        return struct.unpack_from("<I", self.d, o)[0]

    def at(self, rva):
        for size, start, raw, offset in self.sections:
            if start <= rva < start + max(size, raw):
                return rva - start + offset
        raise ValueError("an address outside of the file")

    def metadata(self, clr):
        self.flags = self.u32(clr + 16)
        root = self.at(self.u32(clr + 8))
        resources = self.u32(clr + 24)
        o = root + 16 + self.u32(root + 12)
        streams, number, o = {}, self.u16(o + 2), o + 4
        for _ in range(number):
            start, size = struct.unpack_from("<II", self.d, o)
            end = self.d.index(b"\0", o + 8)
            streams[self.d[o + 8:end].decode()] = (root + start, size)
            o = (end + 4 - (o + 8)) // 4 * 4 + o + 8
        self.names = streams["#Strings"][0]
        self.blobs = streams.get("#Blob", (0, 0))[0]
        us, size = streams.get("#US", (0, 0))
        self.texts = self.d[us:us + size].decode("utf-16-le", "replace") + self.d[us + 1:us + size].decode("utf-16-le", "replace")
        self.tables(streams.get("#~", streams.get("#-"))[0])
        self.resources = []
        for offset, _, name, where in self.rows(40):
            if where == 0 and resources:
                start = self.at(resources) + offset
                self.resources.append((self.text(name), self.d[start + 4:start + 4 + self.u32(start)]))

    def tables(self, t):
        heaps, valid = self.d[t + 6], struct.unpack_from("<Q", self.d, t + 8)[0]
        present = [n for n in range(64) if valid >> n & 1]
        self.count = {n: self.u32(t + 24 + 4 * i) for i, n in enumerate(present)}
        o = t + 24 + 4 * len(present)

        def width(c):
            if isinstance(c, int):
                return c
            if c in "SGB":
                return 4 if heaps & {"S": 1, "G": 2, "B": 4}[c] else 2
            if c[0] == "T" and c[1:].isdigit():
                return 4 if self.count.get(int(c[1:]), 0) > 0xffff else 2
            bits, into = CODED[c]
            return 4 if max(self.count.get(n, 0) for n in into) >= 1 << (16 - bits) else 2

        self.where = {}
        for n in present:
            if n not in TABLES:
                break  # the last ones hold generics: nothing here needs them
            widths = [width(c) for c in TABLES[n]]
            self.where[n] = (o, widths)
            o += sum(widths) * self.count[n]

    def rows(self, n):
        if n not in self.where:
            return
        o, widths = self.where[n]
        layout = struct.Struct("<" + "".join("H" if w == 2 else "I" for w in widths))
        for i in range(self.count[n]):
            yield layout.unpack_from(self.d, o + i * layout.size)

    def text(self, o):
        return self.d[self.names + o:self.d.index(b"\0", self.names + o)].decode("utf-8", "replace")

    def public_key(self):
        """The assembly's name and its public key."""
        for row in self.rows(32):
            o = self.blobs + row[6]
            size, o = (self.d[o], o + 1) if self.d[o] < 128 else ((self.d[o] & 63) << 8 | self.d[o + 1], o + 2)
            return self.text(row[7]), self.d[o:o + size]

    @property
    def x86_code(self):
        """Methods that are machine code: a C++/CLI file, or one that says itself that it is more than IL."""
        return not self.flags & 1 or any(impl & 3 == 1 or (impl & 4 and not flags & 0x2000) for _, impl, flags, _, _, _ in self.rows(6))

    def calls(self):
        """The native libraries, each with the functions that are called."""
        modules = [self.text(row[0]) for row in self.rows(26)]
        out = {}
        for _, _, name, module in self.rows(28):
            if 0 < module <= len(modules):
                out.setdefault(modules[module - 1], set()).add(self.text(name))
        return out

    def references(self):
        return {self.text(row[6]): ".".join(map(str, row[:4])) for row in self.rows(35)}

    def uses(self, library):
        """{method of this file: what it uses of the other .NET file}. Mono looks for that file when it compiles such a method, not before."""
        number = next((i for i, row in enumerate(self.rows(35), 1) if self.text(row[6]).lower() == library.lower()), None)
        if number is None:
            return {}
        types = {i: self.text(row[2]) + "." + self.text(row[1]) for i, row in enumerate(self.rows(1), 1) if row[0] == number << 2 | 2}
        tokens = {0x01000000 | i: name for i, name in types.items()}
        for i, (parent, name, _) in enumerate(self.rows(10), 1):
            if parent & 7 == 1 and parent >> 3 in types:
                tokens[0x0a000000 | i] = types[parent >> 3] + "." + self.text(name)
        owners = [(row[5], self.text(row[1])) for row in self.rows(2)]
        out = {}
        for i, (rva, impl, _, name, _, _) in enumerate(self.rows(6), 1):
            if not rva or impl & 3:
                continue
            o = self.at(rva)
            size, code = (self.d[o] >> 2, o + 1) if self.d[o] & 3 == 2 else (self.u32(o + 4), o + 12)
            body = self.d[code:code + size]
            found = {what for token, what in tokens.items() if struct.pack("<I", token) in body}
            if found:
                owner = [n for first, n in owners if first <= i]
                out[(owner[-1] + "." if owner else "") + self.text(name)] = found
        return out

    def steam(self):
        """The versions of Steam's interfaces that it asks for by name."""
        return sorted(set(re.findall(r"Steam[A-Z][A-Za-z]+\d{3}(?!\d)|STEAM[A-Z]+_INTERFACE_VERSION_?\d+", self.texts)))


def scan(folder, images=None):
    """(what each .NET file is, {native library: functions}, {native file of the game: machine}, Steam's interfaces). images: filled, {file: Image}"""
    files, calls, native, steam = {}, {}, {}, set()
    images = {} if images is None else images

    def add(name, data):
        try:
            image = Image(data)
        except (ValueError, struct.error, IndexError, KeyError, TypeError):
            return
        if not image.dotnet:
            native[os.path.basename(name).lower()] = MACHINES.get(image.machine, hex(image.machine))
            return
        kind = "mixed" if image.x86_code else "IL, x86 only" if image.flags & 2 and not image.flags & 0x20000 else "IL"
        files[name] = (kind, image.references())
        images[name] = image
        for library, functions in image.calls().items():
            calls.setdefault(library.lower().strip(), set()).update(functions)
        steam.update(image.steam())
        for inner, content in image.resources:
            if content[:2] == b"MZ":
                add(name + "!" + inner, content)

    for base, _, names in os.walk(folder):
        for name in sorted(names):
            if name.lower().endswith((".exe", ".dll")):
                path = os.path.join(base, name)
                with open(path, "rb") as f:
                    add(os.path.relpath(path, folder), f.read())
    return files, calls, native, sorted(steam)


def own(library, native):
    """The game's native file that a call goes to, or None for one of Windows'."""
    base = library[:-4] if library.endswith(".dll") else library
    return next((n for n in (base + ".dll", library) if n in native), None)


def in_the_way(images, files):
    """The mixed files that a game cannot do without, as far as this can tell: neither XNA's makers of content nor one that nothing here refers to."""
    referred = {r.lower() for kind, references in files.values() if kind != "mixed" for r in references}
    names = {n: re.split(r"[\\/!]", n)[-1].lower().rsplit(".", 1)[0] for n, (kind, _) in files.items() if kind == "mixed"}
    return sorted(n for n, base in names.items() if n.lower().endswith(".exe") or base in referred and not base.startswith(BUILD_TIME))


def main(folder):
    images = {}
    files, calls, native, steam = scan(folder, images)
    print("== " + folder)
    for name, (kind, references) in files.items():
        xna = sorted("%s %s" % r for r in references.items() if r[0].startswith("Microsoft.Xna"))
        print("%-14s %s%s" % (kind, name, "  (" + ", ".join(xna) + ")" if xna else ""))
    for library, functions in sorted(calls.items()):
        there = own(library, native)
        what = "the game's, " + native[there] if there else "FNA's" if library.replace(".dll", "") in XNA else "Windows', or missing"
        print("calls %-28s %-20s %s" % (library, what, " ".join(sorted(functions)) if there else "%d functions" % len(functions)))
    unused = sorted(n for n in native if n not in {own(c, native) for c in calls})
    if unused:
        print("native, called by none of these: " + ", ".join(unused))
    if steam:
        print("Steam's interfaces: " + " ".join(steam))
    for mixed in (n for n, (kind, _) in files.items() if kind == "mixed"):
        library = re.split(r"[\\/!]", mixed)[-1].rsplit(".", 1)[0]
        for name, image in images.items():
            for method, what in sorted(image.uses(library).items()):
                print("%s uses of %s: %s" % (name + ": " + method, library, ", ".join(sorted(what))))
    stops = in_the_way(images, files)
    need = sorted({own(c, native) for c in calls} - {None})
    print("->", "no .NET file here" if not files else "not on arm64: x86 code in " + ", ".join(stops) if stops
          else "IL alone" + (", with an arm64 " + ", ".join(need) if need else ""))


if __name__ == "__main__":
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    for f in sys.argv[1:]:
        main(f)
