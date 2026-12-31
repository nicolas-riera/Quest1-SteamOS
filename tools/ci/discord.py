#!/usr/bin/env python3
"""discord.py: a release, told on the project's Discord with a webhook (release.yml, once a release has passed its checks).

    discord.py TAG                  to $DISCORD_WEBHOOK: what is new and the downloads, then the fixes, and the role that wants to know is pinged
    discord.py TAG --test           the same to $DISCORD_WEBHOOK_TEST, and nobody is pinged
    discord.py TAG --show           the messages as Discord gets them, on the screen, sent nowhere
    discord.py --file NOTES.md TAG  with this text instead of the release's (to see the next one's before it exists)

A webhook's address is its password: whoever has it writes in the channel. It is one of the repository's secrets, never a file here
(pr_checks.py looks for it), and no message of this program has it."""
import argparse
import json
import os
import re
import subprocess
import sys
import time
import urllib.error
import urllib.request

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from releases import APPS

REPO = "nicolas-riera/Quest1-SteamOS"
ROLE = "1578419858478080061"  # "tell me of releases", on the project's server
COLOUR = 0x1A9FFF
# Discord's own limit for the texts of one message, all of its boxes together
MOST = 4000
V2 = 1 << 15  # the message is made of components: boxes with a coloured edge, and titles
NAMES = {"Windows": "Windows", "Linux GUI": "Linux", "Linux CLI": "Linux, command line", "macOS": "macOS"}


def lines(text):
    """(what is new, what is fixed): the lines of a release's text, as its maintainer left it."""
    text = re.sub(r"<!--.*?-->", "", text.replace("\r\n", "\n"), flags=re.S)
    m = re.search(r"(?ms)^## What's new[^\n]*\n(.*?)(?=^## |^### Pull requests|\Z)", text)
    new, _, fixed = (m.group(1) if m else "").partition("### Fixes")
    return [[x.strip()[2:] for x in part.splitlines() if x.strip().startswith(("- ", "* "))] for part in (new, fixed)]


def cut(line, room):
    """(a beginning of this line of at most `room` characters, what is left of it): at the end of a sentence, else after a comma, else between
    two words, and never inside bold words, code or a link."""
    for mark in (r"[.!?:] ", r"[,;] ", r" "):
        for m in reversed(list(re.finditer(mark, line[:room + 1]))):
            head = line[:m.end()].rstrip()
            if (len(head) * 3 > room or mark == " ") and not head.count("**") % 2 and not head.count("`") % 2 and not re.search(r"\[[^\]]*$|\]\([^)]*$", head):
                return head, line[m.end():].lstrip()
    return line[:room], line[room:]


def filled(said, room):
    """These lines in as few texts of at most `room` characters as it takes, each line whole in one of them if one can hold it."""
    out = [""]
    for line in ("- " + x for x in said):
        while len(line) > room:
            head, line = cut(line, room)
            out += [head, ""] if out[-1] else [head]
        if len(out[-1]) + 1 + len(line) > room:
            out.append("")
        out[-1] = (out[-1] + "\n" + line).strip()
    return [x for x in out if x]


def parts(title, said, room):
    """The texts for these lines under their title, about as long as each other: the last one is not a line left alone."""
    room -= len(title) + len("##  (99/99)\n")
    out = filled(said, room)
    for less in range(room - 50, max(room // 2, max(map(len, said), default=0) + 2), -50):
        tried = filled(said, less)
        if len(tried) > len(out):
            break
        out = tried
    return ["## %s%s\n%s" % (title, " (%d/%d)" % (n + 1, len(out)) if len(out) > 1 else "", x) for n, x in enumerate(out)]


def box(*inside):
    return {"type": 17, "accent_color": COLOUR, "components": [{"type": 10, "content": x} for x in inside]}


def messages(tag, text, files, repo=REPO, test=False):
    """What Discord is sent: the release with what is new and the downloads, then its fixes, in as many messages as their length takes.
    files: the names of the release's files."""
    page = "https://github.com/%s/releases/tag/%s" % (repo, tag)
    links = " · ".join("[%s](https://github.com/%s/releases/download/%s/%s)" % (NAMES[APPS[f][0]], repo, tag, f) for f in APPS if f in files)
    new, fixed = lines(text)
    # (a test has the role's name where the ping will be, as nobody may be pinged by it)
    hello = "Hello everyone! %s\n# Version %s has been released!" % ("(the role's ping)" if test else "<@&%s>" % ROLE, tag.lstrip("v"))
    get = "## Download\n" + (links + "\nInstalling erases the headset: the app offers a backup first." if links else "[On GitHub](%s)" % page)
    get += "\n\n**On SteamOS already?** Steam's settings, System, “Check for updates”.\n[Everything about this release](%s)" % page
    news = parts("What's new", new, MOST - len(hello + get)) or ["## What's new\n[On GitHub](%s)" % page]
    out = [[box(x)] for x in news]
    out[0].insert(0, box(hello))
    out[-1].append(box(get))
    out += [[box(x)] for x in parts("Fixes", fixed, MOST)]
    # (what a text says with an @ pings nobody: only the role that is named here, and only with the first message)
    return [{"flags": V2, "components": c, "allowed_mentions": {"parse": [], "roles": [ROLE] if n == 0 and not test else []}} for n, c in enumerate(out)]


def release(tag, repo=REPO):
    r = json.loads(subprocess.run(["gh", "api", "repos/%s/releases/tags/%s" % (repo, tag)], check=True, stdout=subprocess.PIPE).stdout)
    if r["draft"] or r["prerelease"]:
        raise SystemExit("%s is not a release that headsets are offered: nobody is told" % tag)
    return r["body"] or "", [a["name"] for a in r["assets"]]


def send(hook, said, opener=urllib.request.urlopen, sleep=time.sleep):
    """Nothing it raises has the address."""
    if not re.fullmatch(r"https://(?:\w+\.)?discord(?:app)?\.com/api/(?:v\d+/)?webhooks/\d+/[\w-]+", hook):
        raise SystemExit("the secret is not a Discord webhook's address")
    # (Discord turns Python's own name away)
    ask = urllib.request.Request(hook + "?wait=true&with_components=true", json.dumps(said).encode(), {"Content-Type": "application/json", "User-Agent": "Quest1-SteamOS (release, 1)"})
    for left in (3, 2, 1, 0):
        try:
            with opener(ask, timeout=30) as r:
                return r.status
        except urllib.error.HTTPError as e:
            why, wait = "Discord says %d: %s" % (e.code, e.read()[:300].decode("utf-8", "replace")), float(e.headers.get("Retry-After") or 5)
            if e.code != 429 and e.code < 500:
                break
        except OSError as e:  # (it may have got it: asked again, it would be told twice)
            why = "no answer from Discord (%s)" % type(e).__name__
            break
        if left:
            sleep(min(wait, 60))
    raise SystemExit(why)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("tag")
    ap.add_argument("--test", action="store_true")
    ap.add_argument("--show", action="store_true")
    ap.add_argument("--file")
    a = ap.parse_args(argv)
    if a.file and not (a.test or a.show):
        ap.error("--file is for --test and --show")
    if a.file:
        with open(a.file, encoding="utf-8") as f:
            text, files = f.read(), list(APPS)
    else:
        text, files = release(a.tag)
    said = messages(a.tag, text, files, test=a.test)
    if a.show:
        print(json.dumps(said, indent=1, ensure_ascii=False))
        return 0
    name = "DISCORD_WEBHOOK_TEST" if a.test else "DISCORD_WEBHOOK"
    hook = os.environ.get(name, "").strip()
    if not hook:
        raise SystemExit("the repository has no secret %s" % name)
    print("told: HTTP %d" % send(hook, said[0]))
    for rest in said[1:]:
        try:
            send(hook, rest)
        except SystemExit as e:  # the release is told: to run this again would ping everybody a second time
            print("::warning::a part of it was not told: %s" % e)
    return 0


if __name__ == "__main__":
    sys.exit(main())
