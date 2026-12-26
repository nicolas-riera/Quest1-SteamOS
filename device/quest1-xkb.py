#!/usr/bin/env python3
"""The desktop's spare keys: every character that SteamVR's keyboard may send, on keys that no real keyboard has.

q1desktop gives kwin the characters typed on SteamVR's keyboard (src/q1desktop/kwin_keys.h), and kwin looks for a key that
makes each in the layout in use, KDE's. That one follows Steam's language (Valve's plasma-sync-steam-language.sh), or is the
user's choice; SteamVR's keyboard has its own. An "e" with an accent has no key on a US layout, and a Latin letter has none on a
Russian one: those characters were lost (2026-12-26, #199). So an XKB option, on for all layouts (/etc/xdg/kxkbrc,
holo-desktop.sh), adds keys above 255 that hold them. The layout's own keys come first: kwin takes the first key it finds.

usage: quest1-xkb.py DIR     writes DIR/{rules/evdev,keycodes/quest1,symbols/quest1} (DIR: /etc/xkb, where libxkbcommon looks first)
"""
import ctypes
import os
import sys

FIRST = 264  # an X keycode; X itself knows none above 255: Xwayland leaves these out, and has the layout's own
LAST = 775  # Linux's last key code (KEY_MAX, 767) and the 8 between the two countings
RANGES = [
    (0x20, 0x7e), (0xa1, 0xac), (0xae, 0x17f),  # Latin, Western and Central European
    (0x1a0, 0x1a1), (0x1af, 0x1b0), (0x218, 0x21b), (0x1ea0, 0x1ef9),  # Romanian, Vietnamese
    (0x386, 0x386), (0x388, 0x38a), (0x38c, 0x38c), (0x38e, 0x3a1), (0x3a3, 0x3ce),  # Greek
    (0x400, 0x45f), (0x490, 0x491),  # Cyrillic
    (0x60c, 0x60c), (0x61b, 0x61b), (0x61f, 0x61f), (0x621, 0x63a), (0x640, 0x652), (0x660, 0x669),  # Arabic
    (0xe01, 0xe3a), (0xe3f, 0xe5b),  # Thai
    (0x2013, 0x2014), (0x2018, 0x201a), (0x201c, 0x201e), (0x2020, 0x2022), (0x2026, 0x2026), (0x2030, 0x2030),
    (0x2039, 0x203a), (0x20a9, 0x20a9), (0x20ab, 0x20ac), (0x20b4, 0x20b4), (0x20ba, 0x20ba), (0x20bd, 0x20bd),
    (0x2116, 0x2116), (0x2122, 0x2122),
    (0x3001, 0x3002), (0x300c, 0x300d), (0x3041, 0x3093), (0x30a1, 0x30f6), (0x30fb, 0x30fc),  # Japanese kana
]


def characters():
    return [c for a, b in RANGES for c in range(a, b + 1)]


def keysym(c, lib=[]):
    """A character's keysym as libxkbcommon names it: many have one from before Unicode (EuroSign, Cyrillic_zhe). The layouts have
    those, q1desktop asks kwin for those, and kwin compares the numbers alone."""
    if not lib:
        try:
            lib.append(ctypes.CDLL("libxkbcommon.so.0").xkb_utf32_to_keysym)
        except (OSError, AttributeError):  # (a test elsewhere)
            lib.append(lambda c: c if c < 0x100 else 0x01000000 + c)
    return lib[0](c)


def files():
    chars = characters()
    pairs = [chars[i:i + 2] for i in range(0, len(chars), 2)]  # without Shift, with it
    if FIRST + len(pairs) - 1 > LAST:
        raise SystemExit("quest1-xkb: %d keys, room for %d" % (len(pairs), LAST - FIRST + 1))
    codes = "".join("\t<Q%03d> = %d;\n" % (i, FIRST + i) for i in range(len(pairs)))
    keys = "".join("\tkey <Q%03d> { type = \"%s\", [ %s ] };\n"
                   % (i, "TWO_LEVEL" if len(p) == 2 else "ONE_LEVEL", ", ".join("0x%x" % keysym(c) for c in p))
                   for i, p in enumerate(pairs))
    note = "// made by quest1-xkb.py: the desktop's spare keys\n"
    return {
        "rules/evdev": note + "! option = keycodes\n  quest1:spare = +quest1(spare)\n\n"
                              "! option = symbols\n  quest1:spare = +quest1(spare)\n\n! include %S/evdev\n",
        "keycodes/quest1": note + 'xkb_keycodes "spare" {\n\tminimum = 8;\n\tmaximum = %d;\n%s};\n' % (LAST, codes),
        "symbols/quest1": note + 'partial\nxkb_symbols "spare" {\n%s};\n' % keys,
    }


if __name__ == "__main__":
    if len(sys.argv) != 2:
        raise SystemExit(__doc__)
    for rel, text in files().items():
        p = os.path.join(sys.argv[1], rel)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "w", encoding="ascii", newline="\n") as f:
            f.write(text)
