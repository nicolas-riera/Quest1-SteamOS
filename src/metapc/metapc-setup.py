#!/usr/bin/python3
"""metapc-setup.py: what the window "Meta PC games" needs beside Meta's store (docs/meta-pc-games.md): Steam's library follows the installed games, with
Meta's own pictures, and a game is started through its entry there. Installed as encore-setup.py in the folder that the window looks in (src/encore/main.cpp,
ENCORE_LIB): the commands are those of Encore's script, which does all that is the same for both (the sign-in's page, the entries, the pictures).

  check | browse URL | callback URL | steam [wait] | front    as src/encore/encore-setup.py
  play ID                                                     starts the game's entry in Steam's library"""
import importlib.util
import json
import os
import re
import subprocess
import sys

ENCORE = os.environ.get("METAPC_ENCORE", "/usr/local/lib/encore")
LIB = os.environ.get("ENCORE_LIB", "/usr/local/lib/metapc")
NAME = "Meta PC games"
TOOL = "quest1-sarek"  # the Proton that this system makes ready for PC games (device/holo-steam-session.sh)
# Meta's list gives some games words for their command line. Steam gives an entry's launch options to a shell: only what means nothing to one is taken,
# or is between two quotes there
PLAIN = re.compile(r'(?:[A-Za-z0-9 _./=:,+-]|"[A-Za-z0-9 _./=:,+-]*")*')


def encore():
    """Encore's script, with what is this window's own in the place of Encore's."""
    spec = importlib.util.spec_from_file_location("encore_setup", os.path.join(ENCORE, "encore-setup.py"))
    e = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(e)
    e.LIB, e.WINDOW = LIB, NAME
    e.DATA = os.path.join(os.environ.get("XDG_DATA_HOME") or os.path.expanduser("~/.local/share"), "meta-pc")
    e.STATE = os.path.join(e.DATA, "steam.json")
    e.installed = lambda: installed(e)
    e.wanted = lambda: {e.APP: {"name": NAME}, **{k: dict(g, name=title(g["name"])) for k, g in e.installed().items()}}
    e.entry = lambda key, name: entry(e, key, name)
    e.draw = lambda key, name: draw(e, key, name)
    plain_dress = e.dress
    e.dress = lambda want, state, ask: plain_dress(want, state, ask, e.draw)
    e.tidy = lambda state, ask: None      # Encore's own
    e.register = lambda want, state: None  # Steam itself tells SteamVR of an entry that is marked as VR
    e.by_link = by_link
    return e


def by_link(key, name):
    raise OSError("this Steam has no function to add a game with its Proton")  # the older way of Encore's cannot choose one


def title(name):
    """Beside a game's other versions in the same library (Steam's own, Encore's) it must be seen which one it is."""
    return "%s (Meta PC)" % name


def installed(e):
    r = subprocess.run([os.path.join(LIB, "encore-run"), "status"], stdin=subprocess.DEVNULL, capture_output=True, text=True, timeout=60, check=False)
    for line in reversed(r.stdout.splitlines()):
        answer = json.loads(line)
        if answer.get("ok"):
            return {g["id"]: g for g in answer["installed"] if g.get("complete")}
        break
    raise e.Refused("stopped", "the store program did not say what is installed")


def entry(e, key, name):
    if key == e.APP:
        return {"name": name, "exe": '"/usr/local/bin/metapc"', "dir": '"/usr/local/bin"', "args": ""}
    game = e.installed()[key]
    folder = os.path.join(e.DATA, "data", "games", key)
    words = game.get("arguments") or ""
    words = " " + words.strip() if words.strip() and PLAIN.fullmatch(words) else ""
    return {"name": name, "exe": '"%s"' % os.path.join(folder, game["program"]), "dir": '"%s"' % folder, "vr": True, "tool": TOOL,
            "args": "%s/metapc-run %s %%command%%%s" % (LIB, key, words)}


def draw(e, key, name):
    own, to = e.art(key)
    os.makedirs(to, exist_ok=True)
    subprocess.run([os.path.join(ENCORE, "encore-app"), "--art", name, "" if key == e.APP else own, to], timeout=60, check=True,
                   stdin=subprocess.DEVNULL, env=dict(os.environ, ENCORE_PC="1"))


def play(e, key):
    try:
        with open(e.STATE, encoding="utf-8") as f:
            number = json.load(f).get(key)
    except (OSError, ValueError, AttributeError):
        number = None
    if not isinstance(number, int):
        raise e.Refused("not-installed", "the game has no entry in Steam's library")
    # Steam's own number of an entry, as its desktop shortcuts have it
    subprocess.run(["steam", "steam://rungameid/%d" % (number << 32 | 0x02000000)], timeout=20, check=True, stdin=subprocess.DEVNULL,
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    e.say(ok=True)


def main(argv):
    e = encore()
    command, args = (argv or [""])[0], argv[1:]
    if command == "check" and not args:
        e.say(ok=True)  # no engine to download: the window goes on to the account
        return 0
    if command == "play" and len(args) == 1:
        try:
            play(e, args[0])
        except (e.Refused, OSError, subprocess.SubprocessError) as error:
            e.say(error=getattr(error, "word", "stopped"), text=str(error))
            return 1
        return 0
    if command in ("browse", "callback", "steam", "front"):
        return e.main(argv)
    print(__doc__, file=sys.stderr)
    return 2


if __name__ == "__main__":
    code = main(sys.argv[1:])
    sys.stdout.flush()
    os._exit(code)  # as Encore's: threads that wait on a socket do not hold the end
