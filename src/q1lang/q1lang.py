#!/usr/bin/python3
"""Our words on the headset, in the headset's language (docs/headset-languages.md).

lang/en.json is the source; lang/<code>.json the other languages, with the codes of the PC app (app/lang). The headset's
language is Steam's, read from its registry.vdf. A missing key, an unknown language or an unreadable file is English.
Installed as /usr/local/lib/q1lang by device/holo-steamvr.sh and device/holo-qam.sh. Stdlib only.

Usage: q1lang.py lang          the Steam name of the headset's language
       q1lang.py get KEY       one word
       q1lang.py file          the headset's language's file (for programs that read it themselves: src/encore)
       q1lang.py audio-names   the microphones' names, for PipeWire (device/holo-audio.sh)"""
import copy
import json
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
# Steam's language names (its API codes, registry.vdf) -> our files. Steam's others (arabic, malay) are English.
STEAM = {
    "english": "en", "bulgarian": "bg", "czech": "cs", "danish": "da", "german": "de", "greek": "el", "spanish": "es",
    "latam": "es-419", "finnish": "fi", "french": "fr", "hungarian": "hu", "indonesian": "id", "italian": "it",
    "japanese": "ja", "koreana": "ko", "norwegian": "nb", "dutch": "nl", "polish": "pl", "portuguese": "pt",
    "brazilian": "pt-BR", "romanian": "ro", "russian": "ru", "swedish": "sv", "thai": "th", "turkish": "tr",
    "ukrainian": "uk", "vietnamese": "vi", "schinese": "zh-CN", "sc_schinese": "zh-CN", "tchinese": "zh-TW",
}
REGISTRY = ("~/.steam/registry.vdf", "/home/steamos/.steam/registry.vdf")
PIPEWIRE = "/etc/pipewire/pipewire.conf.d"
NAMES = "59-quest1-mic-names.conf"  # after holo-audio.sh's own (50 to 52)


def registry_language(text):
    """HKCU/Software/Valve/Steam/language of a registry.vdf, or None."""
    path, key = [], None
    for m in re.finditer(r'"((?:\\.|[^"\\])*)"|([{}])', text):
        word, brace = m.group(1), m.group(2)
        if brace == "{":
            path.append((key or "").lower())
            key = None
        elif brace == "}":
            if path:
                path.pop()
            key = None
        elif key is None:
            key = word
        else:
            if key.lower() == "language" and path[-4:] == ["hkcu", "software", "valve", "steam"]:
                return word.lower() or None
            key = None
    return None


def steam_language(files=REGISTRY):
    """Steam's name of the headset's language; "english" when it cannot be told."""
    for name in files:
        try:
            with open(os.path.expanduser(name), encoding="utf-8", errors="replace") as f:
                language = registry_language(f.read())
        except OSError:
            continue
        if language:
            return language
    return "english"


def _load(code):
    try:
        with open(os.path.join(HERE, "lang", code + ".json"), encoding="utf-8") as f:
            data = json.load(f)
        return {k: v for k, v in data.items() if isinstance(v, str) and v}
    except (OSError, ValueError, AttributeError):
        return {}


def words(language=None):
    """Every word in that language (Steam's name; the headset's by default), English where it has none."""
    code = STEAM.get(language or steam_language(), "en")
    return {**_load("en"), **(_load(code) if code != "en" else {})}


def translate_settings(page, table=None):
    """A copy of our section of SteamVR's settings schema with its words in that table. The keys are
    settings.<setting>.<field>; what has no key keeps the schema's own (English) text."""
    table = words() if table is None else table
    page = copy.deepcopy(page)
    for v in page.get("values", []):
        base = "settings.%s." % v.get("name", "").rsplit("/", 1)[-1]
        for field in ("label", "text", "button_label", "confirm_label", "done_label"):
            if field in v and base + field in table:
                v[field] = table[base + field]
        for o in v.get("options", []):
            key = base + "option." + str(o.get("value"))
            if key in table:
                o["label"] = table[key]
        if v.get("control") == "touch_controllers":  # our own rows (touch_controllers.js): they get their words here
            v["words"] = {k[len("touch."):]: t for k, t in table.items() if k.startswith("touch.")}
    return page


def audio_names(table=None, folder=PIPEWIRE):
    """The names of the microphones holo-audio.sh makes, in the headset's language: rules in a file of their own (NAMES), which
    PipeWire reads as it starts and applies to its nodes; no file in English. Until 2026-12-24 the names were changed in
    holo-audio.sh's own files: an update took those for the user's from then on and left its new ones beside them."""
    table, english = words() if table is None else table, _load("en")
    rules = []
    for nodes, key in ((("quest1-mic",), "audio.mic"), (("quest1-mic-aec",), "audio.micEcho"),
                       (("quest1-mic-clean", "quest1-mic-dn-capture"), "audio.micClean")):
        text = table.get(key, "")
        if not text or text == english.get(key) or '"' in text or "\\" in text or "\n" in text:
            continue
        # (the noise filter's nodes have the name of the sound they carry too)
        media = ' media.name = "%s"' % text if key == "audio.micClean" else ""
        rules += ['  { matches = [ { node.name = "%s" } ]\n    actions = { update-props = { node.description = "%s"%s } } }\n'
                  % (node, text, media) for node in nodes]
    path = os.path.join(folder, NAMES)
    new = "# Quest 1 (q1lang.py audio-names): made again at each start, from Steam's language\nnode.rules = [\n%s]\n" % "".join(rules)
    try:
        if not rules:
            if os.path.exists(path):
                os.remove(path)
            return
        old = ""
        if os.path.exists(path):
            with open(path, encoding="utf-8", errors="replace", newline="") as f:
                old = f.read()
        if new != old:
            with open(path + ".new", "w", encoding="utf-8", newline="") as f:
                f.write(new)
            os.chmod(path + ".new", 0o644)
            os.replace(path + ".new", path)
    except OSError as e:
        print("q1lang: %s: %s" % (path, e), file=sys.stderr)


def main(argv):
    if argv == ["lang"]:
        print(steam_language())
    elif len(argv) == 2 and argv[0] == "get":
        text = words().get(argv[1])
        if text is None:
            return 1
        sys.stdout.buffer.write((text + "\n").encode("utf-8"))
    elif argv == ["file"]:
        print(os.path.join(HERE, "lang", STEAM.get(steam_language(), "en") + ".json"))
    elif argv == ["audio-names"]:
        audio_names()
    else:
        print(__doc__, file=sys.stderr)
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
