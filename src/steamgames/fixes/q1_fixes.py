"""q1_fixes.py: what a PC game is made with, and what fixes.tree has for it. q1-proton asks as a game starts; by hand:

  python3 q1_fixes.py FOLDER [APPID]     what it is and what it would get
"""
import mmap
import os
import re
import sys

TREE = os.path.join(os.path.dirname(os.path.realpath(__file__)), "fixes.tree")
UNITY = re.compile(rb"(?<!\d)(\d{1,4}\.\d+\.\d+[abfpx]\d+)")
OPTIONS = "@~&^%#"  # of the mod's: a sign and its number


def head(path, n=4096):
    try:
        with open(path, "rb") as f:
            return f.read(n)
    except OSError:
        return b""


def files(folder, deep=7, most=20000):
    """(folder, name) of a game's files, near ones first."""
    level, seen = [folder], 0
    for _ in range(deep):
        below = []
        for d in level:
            try:
                entries = sorted(os.scandir(d), key=lambda e: e.name)
            except OSError:
                continue
            for e in entries:
                seen += 1
                if seen > most:
                    return
                if e.is_dir(follow_symlinks=False):
                    below.append(e.path)
                else:
                    yield d, e.name
        level = below


def unreal_version(program):
    """"4.27" from the branch's name in the program, "" when it has none."""
    try:
        with open(program, "rb") as f, mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ) as m:
            for mark in ("++UE4+Release-", "++UE5+Release-"):
                at = m.find(mark.encode("utf-16-le"))
                if at >= 0:
                    text = m[at:at + 2 * len(mark) + 16].decode("utf-16-le", "ignore")[len(mark):]
                    found = re.match(r"\d+\.\d+", text)
                    return found[0] if found else mark[4]
    except (OSError, ValueError):
        pass
    return ""


def what(folder, app="", exe=""):
    """{"engine", "version", "code", "vr", "app", "exe"}. Nothing here runs or changes the game."""
    is_ = {"engine": "", "version": "", "code": "", "vr": False, "app": str(app), "exe": os.path.basename(exe)}
    programs = []
    for d, name in files(folder):
        low = name.lower()
        if low == "unityplayer.dll":
            is_["engine"] = "unity"
        elif low == "gameassembly.dll":
            is_["code"] = "il2cpp"
        elif low.startswith("mono") and low.endswith(".dll") and not is_["code"] and "managed" not in d.lower():
            is_["code"] = "mono"
        elif low in ("globalgamemanagers", "data.unity3d", "maindata") and not is_["version"]:
            found = UNITY.search(head(os.path.join(d, name)))
            if found:
                is_["engine"], is_["version"] = "unity", found[1].decode()
        elif low in ("openvr_api.dll", "openxr_loader.dll", "ovrplugin.dll"):
            is_["vr"] = True
        elif low.endswith(".exe") and re.search(r"[\\/]Binaries[\\/]Win(64|32|GDK)$", d) and not re.search(r"[\\/]Engine[\\/]", d):
            programs.append(os.path.join(d, name))
    if is_["engine"] != "unity":
        is_["code"] = ""
        if programs:
            program = max(programs, key=os.path.getsize)  # (what lies in the first folder only starts it)
            is_.update(engine="unreal", version=unreal_version(program), exe=os.path.basename(program))
    return is_


def true_of(part, is_):
    kind, _, rest = part.partition(" ")
    if kind == "any":
        return True
    if kind == "vr":
        return is_["vr"]
    if kind == "app":
        return rest == is_["app"]
    return kind == is_["engine"] and (not rest or rest == is_["code"] or bool(is_["version"]) and is_["version"].startswith(rest))


def join(have, more):
    """The mod's letters of two parts of the way: all of both, the later one's numbers."""
    def split(t):
        return re.match(r"[A-Za-z]*", t)[0], dict(re.findall(r"([%s])(\d+)" % re.escape(OPTIONS), t))
    if more.startswith("-"):
        letters, numbers = split(have)
        return "".join(c for c in letters if c not in more[1:]) + "".join(k + v for k, v in numbers.items())
    (a, n), (b, m) = split(have), split(more)
    return a + "".join(c for c in b if c not in a) + "".join(k + v for k, v in {**n, **m}.items())


def read(tree=TREE):
    """[(part, mark, text, note)] in the file's order. A line that is none of these is an error: a slip must not pass unseen."""
    out, part = [], None
    with open(tree, encoding="utf-8") as f:
        for n, line in enumerate(f, 1):
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            if line.startswith("[") and line.endswith("]"):
                part = line[1:-1]
                if not re.fullmatch(r"any|vr|(unity|unreal)( [\w.]+)?|app \d+", part):
                    raise ValueError("%s:%d: no such part: %s" % (tree, n, part))
                continue
            text, _, note = line[2:].partition(" # ")
            if part is None or line[:2] not in ("+ ", "? ", "- ") or line[0] != "-" and not re.match(r"mod:\S+$|[A-Z][A-Z0-9_]*=", text):
                raise ValueError("%s:%d: %s" % (tree, n, line))
            out.append((part, line[0], text.strip(), note.strip()))
    return out


def fixes(is_, tree=TREE, unproven=False, mods=False):
    """({name: value} for the game's environment, the parts it went through). mods: also what is for the mod, which is code
    inside the game: an anti-cheat may object to it, so it is given only where the launch options ask for it."""
    env, mod, way = {}, "", []
    for part, mark, text, _ in read(tree):
        if not true_of(part, is_):
            continue
        if part not in way:
            way.append(part)
        if mark == "-" or mark == "?" and not unproven or not mods and text.startswith(("mod:", "QUEST1_MOD_")):
            continue
        if text.startswith("mod:"):
            mod = join(mod, text[4:])
        else:
            name, _, value = text.partition("=")
            env[name] = value.replace("{exe}", is_["exe"])
    if mod:
        env["QUEST1_MOD_ON"] = mod
    return env, way


def for_game(argv, env, tree=TREE):
    """What q1-proton adds. Never stops a game from starting: without the tree it starts as it did before."""
    if env.get("QUEST1_FIXES") == "off":
        return {}
    exe = next((a for a in argv if a.lower().endswith(".exe")), "")
    folder = env.get("STEAM_COMPAT_INSTALL_PATH") or os.path.dirname(exe)
    try:
        is_ = what(folder, env.get("SteamAppId") or env.get("STEAM_COMPAT_APP_ID", ""), exe) if folder else None
        got, way = fixes(is_, tree, env.get("QUEST1_FIXES") == "all", env.get("QUEST1_MODS") == "1") if is_ else ({}, [])
        print("q1-proton: %s: %s" % (" > ".join(way), " ".join("%s=%s" % i for i in got.items()) or "nothing more"), file=sys.stderr)
        return got
    except (OSError, ValueError) as e:
        print("q1-proton: no fixes: %s" % e, file=sys.stderr)
        return {}


if __name__ == "__main__":
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    game = what(sys.argv[1], sys.argv[2] if len(sys.argv) > 2 else "")
    print(" ".join("%s=%s" % i for i in game.items()))
    for label, every, mods in (("gets", False, False), ("with QUEST1_MODS=1", False, True), ("with unproven ones and the mod", True, True)):
        got, way = fixes(game, unproven=every, mods=mods)
        if label == "gets":
            print(" > ".join(way))
        print(label + ": " + ("\n      ".join("%s=%s" % i for i in got.items()) or "nothing more"))
