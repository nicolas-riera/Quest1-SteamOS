#!/usr/bin/env python3
"""discord.py: a release, told on the project's Discord with a webhook (release.yml, once a release has passed its checks).

    discord.py TAG                  two messages to $DISCORD_WEBHOOK (what is new, the fixes), and the role that wants to know is pinged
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
SITE = "https://nicolas-riera.github.io/Quest1-SteamOS/"
ROLE = "1578419858478080061"  # "tell me of releases", on the project's server
COLOUR = 0x1A9FFF
# Discord's own limit for the texts of one message, all of its boxes together
MOST = 4000
V2 = 1 << 15  # the message is made of components: boxes with a coloured edge, titles, a picture
NAMES = {"Windows": "Windows", "Linux GUI": "Linux", "Linux CLI": "Linux, command line", "macOS": "macOS"}


def lines(text):
    """(what is new, what is fixed): the lines of a release's text, as its maintainer left it."""
    text = re.sub(r"<!--.*?-->", "", text.replace("\r\n", "\n"), flags=re.S)
    m = re.search(r"(?ms)^## What's new[^\n]*\n(.*?)(?=^## |^### Pull requests|\Z)", text)
    new, _, fixed = (m.group(1) if m else "").partition("### Fixes")
    return [[x.strip()[2:] for x in part.splitlines() if x.strip().startswith(("- ", "* "))] for part in (new, fixed)]


def fitting(said, room, rest):
    """The first of these lines that fit into `room` characters with rest(how many are left out) after them."""
    for n in range(len(said), -1, -1):
        text = "\n".join("- " + x for x in said[:n]) + ("\n" + rest(len(said) - n) if n < len(said) else "")
        if len(text) <= room:
            return text.strip()
    return ""


def box(*inside):
    return {"type": 17, "accent_color": COLOUR, "components": [{"type": 10, "content": x} if isinstance(x, str) else x for x in inside]}


def messages(tag, text, files, repo=REPO, test=False):
    """What Discord is sent, two messages: the release with what is new and the downloads, then its fixes. files: the names of the release's files."""
    page = "https://github.com/%s/releases/tag/%s" % (repo, tag)
    links = " · ".join("[%s](https://github.com/%s/releases/download/%s/%s)" % (NAMES[APPS[f][0]], repo, tag, f) for f in APPS if f in files)
    more = lambda n: "[and %d more](%s)" % (n, page)
    new, fixed = lines(text)
    # (a test has the role's name where the ping will be, as nobody may be pinged by it)
    hello = "Hello everyone! %s\n# Version %s has been released!" % ("(the role's ping)" if test else "<@&%s>" % ROLE, tag.lstrip("v"))
    get = "## Download\n" + (links + "\nInstalling erases the headset: the app offers a backup first." if links else "[On GitHub](%s)" % page)
    get += "\n\n**On SteamOS already?** Steam's settings, System, “Check for updates”.\n[Everything about this release](%s)" % page
    title = "## What's new\n"
    news = title + (fitting(new, MOST - len(hello + title + get), more) or "[On GitHub](%s)" % page)
    banner = {"type": 12, "items": [{"media": {"url": SITE + "assets/og.jpg"}, "description": "SteamOS on the Oculus Quest"}]}
    out = [[box(hello, banner), box(news), box(get)]]
    title = "## Fixes\n"
    if fixed:
        out.append([box(title + fitting(fixed, MOST - len(title), more))])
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
            print("::warning::the fixes were not told: %s" % e)
    return 0


if __name__ == "__main__":
    sys.exit(main())
