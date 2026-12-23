#!/usr/bin/python3
"""Our words on the headset, in the headset's language (docs/headset-languages.md).

lang/en.json is the source; lang/<code>.json the other languages, with the codes of the PC app (app/lang). The headset's
language is Steam's, read from its registry.vdf. A missing key, an unknown language or an unreadable file is English.
Installed as /usr/local/lib/q1lang by device/holo-steamvr.sh and device/holo-qam.sh. Stdlib only.

Usage: q1lang.py lang          the Steam name of the headset's language
       q1lang.py get KEY       one word
       q1lang.py audio-names   the microphones' names in PipeWire's configuration (device/holo-audio.sh)"""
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
    """The names of the microphones holo-audio.sh makes, in the headset's language. PipeWire reads them as it starts."""
    table = words() if table is None else table
    every = r'((?:node\.description|media\.name) = ")[^"\n]*(")'
    one = r'(node\.name = "%s"\s*node\.description = ")[^"\n]*(")'
    for name, pattern, key in (("50-quest1-audio.conf", one % "quest1-mic", "audio.mic"),
                               ("51-quest1-mic-aec.conf", one % "quest1-mic-aec", "audio.micEcho"),
                               ("52-quest1-mic-denoise.conf", every, "audio.micClean")):
        path, text = os.path.join(folder, name), table.get(key, "")
        if not text or '"' in text or "\\" in text or "\n" in text:
            continue
        try:
            with open(path, encoding="utf-8", newline="") as f:
                old = f.read()
            new = re.sub(pattern, lambda m: m.group(1) + text + m.group(2), old)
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
    elif argv == ["audio-names"]:
        audio_names()
    else:
        print(__doc__, file=sys.stderr)
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
