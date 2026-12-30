#!/usr/bin/env python3
"""missing.py ENGINE APK...: what the libraries of Quest games ask of Android that Encore's engine does not have.

An engine that lacks a function lets the game start and ends it at the first call; this finds them all without starting a game. On the
headset, as steamos, for every installed game:
  E=~/.local/share/encore; python3 missing.py $E/engine/current/encore-engine $(find $E -name '*.apk')
"has it" is: the name is in the engine's file, as each function is registered by its name. So a name that is there for another reason hides
a missing one, and what the engine has for 64-bit games alone (core/a32_a64_only.inc) is not told apart for a 32-bit one. Names that the
engine puts together are left out by BUILT. Weak names are not looked at: they may be missing on Android too. A program (lib*.so with
__libc_init) is not a game's library.
"""
import os
import re
import struct
import sys
import zipfile

BUILT = re.compile(rb"AMEDIAFORMAT_KEY_|vk[A-Z]|gl[A-Z]")
# the engine answers for these itself: what a game's copy of them has says nothing
REPLACED = ("libvrapi.so", "libopenxr_loader.so", "libovrplatformloader.so")
ABIS = ("lib/arm64-v8a/", "lib/armeabi-v7a/")


def symbols(elf):
    """(what the library gives, what it needs) of an ELF file for arm or arm64."""
    if elf[:4] != b"\x7fELF":
        return set(), set()
    wide = elf[4] == 2
    shoff, = struct.unpack_from("<Q" if wide else "<I", elf, 0x28 if wide else 0x20)
    size, count = struct.unpack_from("<HH", elf, 0x3a if wide else 0x2e)
    sections = [struct.unpack_from("<IIQQQQII" if wide else "<IIIIIIII", elf, shoff + i * size) for i in range(count)] if shoff else []
    gives, needs = set(), set()
    for _, kind, _, _, offset, length, link, _ in sections:
        if kind != 11:  # SHT_DYNSYM
            continue
        strings = sections[link][4]
        for at in range(offset, offset + length, 24 if wide else 16):
            if wide:
                name, info, _, section = struct.unpack_from("<IBBH", elf, at)
            else:
                name, _, _, info, _, section = struct.unpack_from("<IIIBBH", elf, at)
            text = elf[strings + name:elf.index(b"\0", strings + name)]
            if text and section:
                gives.add(text)
            elif text and info >> 4 != 2:  # not weak
                needs.add(text)
    return gives, needs


def missing(engine_names, apk):
    """{library: names} of the first processor that the APK has code for."""
    with zipfile.ZipFile(apk) as z:
        for abi in ABIS:
            libraries = {n[len(abi):]: symbols(z.read(n)) for n in z.namelist() if n.startswith(abi) and n.endswith(".so")}
            if libraries:
                break
        else:
            return {}
    there = set().union(*(gives for n, (gives, _) in libraries.items() if n not in REPLACED)) | engine_names
    found = {n: sorted(s.decode() for s in needs - there if not BUILT.match(s)) for n, (_, needs) in libraries.items()
             if n not in REPLACED}
    return {n: names for n, names in found.items() if names}


def main(engine, *apks):
    with open(engine, "rb") as f:
        engine_names = set(re.findall(rb"[A-Za-z_][A-Za-z0-9_]+", f.read()))
    for apk in apks:
        try:
            found = missing(engine_names, apk)
        except (OSError, zipfile.BadZipFile) as e:
            found = {"": [str(e)]}
        print("%s: %s" % (os.path.basename(apk), "nothing" if not found else ""))
        for library, names in sorted(found.items()):
            print("  %s: %s" % (library, " ".join(names)))


if __name__ == "__main__":
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    main(*sys.argv[1:])
