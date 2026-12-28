#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""a32_routines.py OUT.inc OBJECT.o...: the functions of guest_a32.S and guest_a32_sort.c, for the game's ARM, as a C++ table {name, words}.
An ELF of 32 bits has all that is needed: no other tool of the ARM kind on the machine that builds."""
import struct
import sys


def routines(path):
    d = open(path, "rb").read()
    assert d[:6] == b"\x7fELF\x01\x01", "not a little-endian 32-bit ELF"
    shoff, shentsize, shnum, shstr = struct.unpack_from("<I", d, 32)[0], *struct.unpack_from("<HHH", d, 46)
    sections = [struct.unpack_from("<10I", d, shoff + i * shentsize) for i in range(shnum)]
    text = lambda table, at: d[sections[table][4] + at:d.index(b"\0", sections[table][4] + at)].decode()
    names = [text(shstr, s[0]) for s in sections]
    code = names.index(".text")
    assert not any(s[1] in (4, 9) and s[7] == code and s[5] for s in sections), "a routine is not position independent"
    symtab = next(s for s in sections if s[1] == 2)
    out = []
    for at in range(symtab[4], symtab[4] + symtab[5], symtab[9]):
        name, value, size, info, _, where = struct.unpack_from("<IIIBBH", d, at)
        if info & 15 == 2 and where == code:
            assert value % 4 == 0 and size and size % 4 == 0
            start = sections[code][4] + value
            out.append((value, text(symtab[6], name), struct.unpack_from("<%dI" % (size // 4), d, start)))
    assert out
    return out


out = [r for path in sys.argv[2:] for r in routines(path)]
with open(sys.argv[1], "w", newline="\n") as f:
    f.write("// made from guest_a32.S and guest_a32_sort.c by tools/codegen/a32_routines.py\n")
    for _, name, words in out:
        f.write("inline constexpr std::uint32_t k_%s[] = {%s};\n" % (name, ", ".join("0x%08x" % w for w in words)))
    f.write("inline constexpr struct { std::string_view name; std::span<const std::uint32_t> words; } kRoutines[] = {\n%s};\n" %
            "".join('    {"%s", k_%s},\n' % (n, n) for _, n, _ in out))
