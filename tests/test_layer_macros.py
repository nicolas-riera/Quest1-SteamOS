"""The Vulkan layer (src/vklayer-steamvr) is one translation unit made of all its files, so a macro's name is everybody's.

2026-12-25: a new header called the size of something Q1_APP_LAYER, which quest1_compat.c defines as 0 (1 for an Android application, which has no
dma-bufs). The files after it were built as for Android, and vrcompositor crashed at each start. The compiler only warns of it."""
import os
import re

import pytest

LAYER = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "src", "vklayer-steamvr")
LINE = re.compile(r'^[ \t]*#[ \t]*(?:include[ \t]+"([^"]+)"|define[ \t]+(\w+)(.*)|undef[ \t]+(\w+)|ifndef[ \t]+(\w+))')


def clashes(name, read, known=None, seen=None):
    """The macros that a second file defines with another value, in the order in which the compiler reads the files."""
    known, seen, found, guard = {} if known is None else known, set() if seen is None else seen, [], None
    text = read(name)
    if text is None or (name in seen and "#pragma once" in text):
        return found
    seen.add(name)
    for line in text.replace("\\\n", " ").split("\n"):
        m = LINE.match(line)
        if not m:
            continue
        include, define, value, undef, ifndef = m.groups()
        if include:
            found += clashes(include, read, known, seen)
        elif undef:
            known.pop(undef, None)
        elif ifndef:
            guard = ifndef
        elif define != guard or define not in known:
            value = " ".join(re.sub(r"/\*.*?\*/|//.*", "", value).split())
            if known.setdefault(define, (value, name))[0] != value and known[define][1] != name:  # (one file's own: the two sides of an #if)
                found.append("%s: %s in %s, %s in %s" % (define, known[define][0], known[define][1], value, name))
    return found


def from_disk(name):
    path = os.path.join(LAYER, name)
    if not os.path.isfile(path):
        return None  # (another folder's)
    with open(path, encoding="utf-8", errors="replace") as f:
        return f.read()


@pytest.mark.parametrize("unit", ["quest1_compat.c", "quest1_android.c"])
def test_no_macro_has_two_meanings(unit):
    assert clashes(unit, from_disk) == []


def test_a_clash_is_found():
    files = {"a.c": '#include "b.h"\n#define X 0 // ours\n#include "c.h"\n', "b.h": "#pragma once\n#define Y(a) a\n#undef Z\n",
             "c.h": '#include "b.h"\n#ifndef Y\n#define Y 2\n#endif\n#define X 928\n'}
    assert clashes("a.c", files.get) == ["X: 0 in a.c, 928 in c.h"]
