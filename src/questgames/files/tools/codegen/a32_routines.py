#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""a32_routines.py OUT.inc OBJECT.o...: the functions of guest_a32.S and guest_a32_sort.c, or of guest_a64.S, for the game's ARM, as a C++
table {name, words}. --whole=ELF: a linked piece of code with its constants (guest_a64_math.c), as kWhole and where each function begins in it.
The ELF has all that is needed: no other tool of the ARM kind on the machine that builds."""
import struct
import sys


def routines(path):
    d = open(path, "rb").read()
    assert d[:4] == b"\x7fELF" and d[4] in (1, 2) and d[5] == 1, "not a little-endian ELF"
    wide = d[4] == 2
    shoff, shentsize, shnum, shstr = struct.unpack_from(*(("<Q", d, 40) if wide else ("<I", d, 32)))[0], *struct.unpack_from("<HHH", d, 58 if wide else 46)
    sections = [struct.unpack_from("<IIQQQQIIQQ" if wide else "<10I", d, shoff + i * shentsize) for i in range(shnum)]
    text = lambda table, at: d[sections[table][4] + at:d.index(b"\0", sections[table][4] + at)].decode()
    names = [text(shstr, s[0]) for s in sections]
    code = names.index(".text")
    assert not any(s[1] in (4, 9) and s[7] == code and s[5] for s in sections), "a routine is not position independent"
    symtab = next(s for s in sections if s[1] == 2)
    out = []
    for at in range(symtab[4], symtab[4] + symtab[5], symtab[9]):
        if wide:
            name, info, _, where, value, size = struct.unpack_from("<IBBHQQ", d, at)
        else:
            name, value, size, info, _, where = struct.unpack_from("<IIIBBH", d, at)
        if info & 15 == 2 and where == code:
            assert value % 4 == 0 and size and size % 4 == 0
            start = sections[code][4] + value
            out.append((value, text(symtab[6], name), info >> 4, struct.unpack_from("<%dI" % (size // 4), d, start)))
    assert out
    return out


def whole(path):
    """All of .text, and the functions in it that are not its own (static)."""
    found = routines(path)
    d = open(path, "rb").read()
    shoff, (shentsize, shnum, _) = struct.unpack_from("<Q", d, 40)[0], struct.unpack_from("<HHH", d, 58)
    text = next(s for s in (struct.unpack_from("<IIQQQQIIQQ", d, shoff + i * shentsize) for i in range(shnum)) if s[1] == 1 and s[2] & 4)
    assert text[3] == 0 and text[5] % 4 == 0, "not linked at 0"
    return [(name, value // 4) for value, name, bind, _ in found if bind], struct.unpack_from("<%dI" % (text[5] // 4), d, text[4])


out = [(at, name, words) for path in sys.argv[2:] if not path.startswith("--") for at, name, _, words in routines(path)]
with open(sys.argv[1], "w", newline="\n") as f:
    f.write("// made by tools/codegen/a32_routines.py\n")
    for _, name, words in out:
        f.write("inline constexpr std::uint32_t k_%s[] = {%s};\n" % (name, ", ".join("0x%08x" % w for w in words)))
    f.write("inline constexpr struct { std::string_view name; std::span<const std::uint32_t> words; } kRoutines[] = {\n%s};\n" %
            "".join('    {"%s", k_%s},\n' % (n, n) for _, n, _ in out))
    for path in (a[8:] for a in sys.argv[2:] if a.startswith("--whole=")):
        starts, words = whole(path)
        f.write("inline constexpr std::uint32_t kWhole[] = {%s};\n" % ", ".join("0x%08x" % w for w in words))
        f.write("inline constexpr struct { std::string_view name; std::uint32_t word; } kWholeStarts[] = {%s};\n" % ", ".join('{"%s", %d}' % s for s in starts))
