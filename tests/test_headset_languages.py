"""Our words on the headset (src/q1lang, docs/headset-languages.md): every language has every word, the English of each surface is
en.json's, nothing of the surfaces converted is written outside of it, and Steam's languages all lead to a file."""
import json
import os
import re
import runpy
import subprocess
import sys
from pathlib import Path

import pytest

from conftest import ROOT

sys.path.insert(0, os.path.join(ROOT, "src", "q1lang"))
import q1lang  # noqa: E402

LANG = Path(ROOT, "src/q1lang/lang")
SCHEMA = Path(ROOT, "src/steamvr-quest1/quest1/resources/settings/quest1_settingsschema.json")
# Steam's client languages (the folder steamui/localization of the headset), by its API names
CLIENT = ("english bulgarian czech danish german greek spanish latam finnish french hungarian indonesian italian japanese koreana "
          "norwegian dutch polish portuguese brazilian romanian russian swedish thai turkish ukrainian vietnamese schinese "
          "tchinese").split()


def load(code):
    return json.loads((LANG / (code + ".json")).read_text(encoding="utf-8"))


EN = load("en")
CODES = sorted(p.stem for p in LANG.glob("*.json"))


def read(path):
    return Path(ROOT, path).read_text(encoding="utf-8")


def test_the_languages_are_the_apps():
    # these are the app's alone: the headset's language is Steam's, which has no such ones
    assert CODES == sorted(p.stem for p in Path(ROOT, "app/lang").glob("*.json") if p.stem not in ("uwu", "uwuplus", "rudeen", "rudefr", "brainrotfr", "curseofra"))


@pytest.mark.parametrize("code", CODES)
def test_a_language_has_every_word(code):
    words = load(code)
    assert list(words) == list(EN)
    for key, text in words.items():
        assert text.strip() == text and text, key
        assert "\n" not in text and "\r" not in text, key
        assert re.findall(r"\{\d\}", text) == re.findall(r"\{\d\}", EN[key]), key
    if code != "en":  # a file left in English: the long sentences are never the same
        assert not [k for k in words if len(EN[k]) > 30 and words[k] == EN[k]]
    assert not any('"' in words[k] or "\\" in words[k] for k in words if k.startswith("audio."))


def test_every_language_of_steam_leads_to_a_file():
    assert set(CLIENT) <= set(q1lang.STEAM)
    assert sorted({q1lang.STEAM[n] for n in CLIENT}) == CODES
    assert set(q1lang.STEAM.values()) <= set(CODES)


def test_english_for_what_is_not_known(monkeypatch, tmp_path):
    assert q1lang.words("arabic") == EN and q1lang.words("klingon") == EN
    assert q1lang.steam_language([str(tmp_path / "none")]) == "english"
    (tmp_path / "lang").mkdir()
    (tmp_path / "lang/en.json").write_text('{"a": "A", "b": "B"}', encoding="utf-8")
    (tmp_path / "lang/fr.json").write_text('{"a": "Ah", "b": ""}', encoding="utf-8")
    monkeypatch.setattr(q1lang, "HERE", str(tmp_path))
    assert q1lang.words("french") == {"a": "Ah", "b": "B"}
    assert q1lang.words("german") == {"a": "A", "b": "B"}


def registry(language):
    return ('"Registry"\n{\n\t"HKLM"\n\t{\n\t\t"Software"\n\t\t{\n\t\t\t"Valve"\n\t\t\t{\n\t\t\t\t"Steam"\n\t\t\t\t{\n'
            '\t\t\t\t\t"language"\t\t"german"\n\t\t\t\t}\n\t\t\t}\n\t\t}\n\t}\n\t"HKCU"\n\t{\n\t\t"Software"\n\t\t{\n'
            '\t\t\t"Valve"\n\t\t\t{\n\t\t\t\t"Steam"\n\t\t\t\t{\n\t\t\t\t\t"RunningAppID"\t\t"0"\n\t\t\t\t\t"Apps"\n'
            '\t\t\t\t\t{\n\t\t\t\t\t\t"7"\n\t\t\t\t\t\t{\n\t\t\t\t\t\t\t"language"\t\t"thai"\n\t\t\t\t\t\t}\n\t\t\t\t\t}\n'
            '\t\t\t\t\t"language"\t\t"%s"\n\t\t\t\t}\n\t\t\t}\n\t\t}\n\t}\n}\n' % language)


def test_the_language_is_steams(tmp_path):
    p = tmp_path / "registry.vdf"
    p.write_text(registry("french"), encoding="utf-8")
    assert q1lang.steam_language([str(tmp_path / "none"), str(p)]) == "french"
    assert q1lang.registry_language("not a registry {{{ }}}") is None


def fields(page):
    """{key: English} of everything our section of SteamVR's settings shows (units such as "50 Hz" are the same everywhere)."""
    out = {}
    for v in page["values"]:
        base = "settings.%s." % v["name"].rsplit("/", 1)[-1]
        for f in ("label", "text", "button_label", "confirm_label", "done_label"):
            if f in v:
                out[base + f] = v[f]
        for o in v.get("options", []):
            if not re.fullmatch(r"\d+ Hz", o["label"]):
                out[base + "option." + o["value"]] = o["label"]
    return out


def test_the_settings_page_is_all_in_the_words():
    """A setting added to the page needs its words in en.json and in every language."""
    page = json.loads(SCHEMA.read_text(encoding="utf-8"))
    assert fields(page) == {k: v for k, v in EN.items() if k.startswith("settings.")}


def test_the_settings_page_in_a_language():
    page = json.loads(SCHEMA.read_text(encoding="utf-8"))
    french = q1lang.translate_settings(page, q1lang.words("french"))
    assert page == json.loads(SCHEMA.read_text(encoding="utf-8"))  # a copy
    table = load("fr")
    assert fields(french) == {k: table[k] for k in fields(page)}
    assert french["title"] == "Oculus Quest"
    assert [v["name"] for v in french["values"]] == [v["name"] for v in page["values"]]
    rows = next(v for v in french["values"] if v["control"] == "touch_controllers")
    assert rows["words"]["forget"] == table["touch.forget"]
    english = q1lang.translate_settings(page, q1lang.words("english"))
    assert fields(english) == fields(page)


def test_steamvr_q1_writes_the_page_in_the_headsets_language(tmp_path):
    """The merge steamvr-q1 makes before vrserver starts, as device/holo-steamvr.sh writes it."""
    script = read("device/holo-steamvr.sh")
    code = re.search(r"""\$XDG_RUNTIME_DIR/quest1-settingsschema\.vrsettings" <<'PY'\n(.*?)^PY$""", script, re.S | re.M)[1]
    code = code.replace("/usr/local/lib/q1lang", Path(ROOT, "src/q1lang").as_posix())
    (tmp_path / "res").mkdir()
    (tmp_path / "res/settingsschema.vrsettings").write_text("[]", encoding="utf-8")
    (tmp_path / ".steam").mkdir()
    (tmp_path / ".steam/registry.vdf").write_text(registry("japanese"), encoding="utf-8")
    out = tmp_path / "res/out.vrsettings"
    env = dict(os.environ, HOME=str(tmp_path), USERPROFILE=str(tmp_path), PYTHONDONTWRITEBYTECODE="1")
    subprocess.run([sys.executable, "-c", code, str(tmp_path / "res"), str(SCHEMA), str(out)], env=env, check=True,
                   capture_output=True)
    page = json.loads(out.read_text(encoding="utf-8"))[0]
    assert fields(page)["settings.handTracking.label"] == load("ja")["settings.handTracking.label"]


def test_the_touch_controllers_rows_words():
    src = read("src/steamvr-quest1/touch_controllers.js")
    block = re.search(r"const ENGLISH = \{(.*?)\};", src, re.S)[1]
    english = {"touch." + k: v for k, v in re.findall(r"(\w+): '([^']*)'", block)}
    assert english == {k: v for k, v in EN.items() if k.startswith("touch.")}
    rest = src.replace(block, "")
    assert not [v for v in english.values() if "'" + v + "'" in rest]
    assert "words:%s.words" in read("device/holo-steamvr.sh")


def test_the_quick_menus_words():
    src = read("src/q1qam/inject.js")
    said = dict(re.findall(r"t\('((?:qam|effect|color)\.\w+)', '([^']*)'\)", src))
    said.update({"color." + k: v for k, v in re.findall(r"\['(\w+)', '([A-Z][^']+)', '[0-9a-f]{6}'\]", src)})
    assert said == {k: v for k, v in EN.items() if k.startswith(("qam.", "color."))}
    # no text left beside them
    assert [t for t in re.findall(r"\b(?:label|description|children): '([A-Z][a-z][^']*)'", src) if t != "Oculus Quest"] == []
    assert not re.findall(r"pick\('\w+', '", src)


def test_every_led_effect_has_words():
    block = re.search(r"static const char \*effects\[\] = \{(.*?)\n\};", read("src/q1led/q1led.c"), re.S)[1]
    names = re.findall(r'^\s*"(\w+)', block, re.M)
    assert len(names) > 20
    assert {"effect." + n: n.replace("_", " ") for n in names} == {k: v for k, v in EN.items() if k.startswith("effect.")}


def test_the_quick_menu_gets_them(monkeypatch, tmp_path):
    monkeypatch.setenv("XDG_RUNTIME_DIR", str(tmp_path))
    monkeypatch.setenv("Q1QAM_LANG", str(Path(ROOT, "src/q1lang")))
    monkeypatch.setattr(sys, "dont_write_bytecode", True)
    lang, words = runpy.run_path(str(Path(ROOT, "src/q1qam/q1qamd")))["menu_words"]()
    assert lang in q1lang.STEAM or lang == "english"
    assert words["french"]["qam.speed"] == load("fr")["qam.speed"] and "english" not in words
    assert set(words["german"]) == {k for k in EN if k.startswith(("qam.", "color.", "effect.", "video.refreshRate"))}


def test_the_microphones_names(tmp_path):
    """On the files as holo-audio.sh writes them, which stay as they are: an update must know them for its own. (PipeWire 1.4.2 on a
    PC gave its nodes these names, 2026-12-24.)"""
    src = read("device/holo-audio.sh")
    files = {}
    for n in ("50-quest1-audio.conf", "51-quest1-mic-aec.conf", "52-quest1-mic-denoise.conf"):
        # PipeWire's file (WirePlumber has one of the same name)
        conf = re.search(r"cat > /etc/pipewire/pipewire\.conf\.d/%s <<'EOF'\n(.*?\n)EOF\n" % n.replace(".", r"\."), src, re.S)[1]
        (tmp_path / n).write_bytes(conf.encode())
        files[n] = conf
    nodes = re.findall(r'node\.name = "([^"]*)"\s*node\.description = "([^"]*)"', "".join(files.values()))
    assert dict(nodes) == {"quest1-output": "Quest 1", "quest1-mic": EN["audio.mic"], "quest1-mic-aec": EN["audio.micEcho"],
                           "quest1-mic-clean": EN["audio.micClean"]}
    assert 'node.name = "quest1-mic-dn-capture"' in files["52-quest1-mic-denoise.conf"]
    assert files["52-quest1-mic-denoise.conf"].count('"%s"' % EN["audio.micClean"]) == 3  # both nodes, and what they carry

    names = tmp_path / q1lang.NAMES
    assert sorted([*files, q1lang.NAMES])[-1] == q1lang.NAMES
    renamed = lambda: dict(re.findall(r'node\.name = "([^"]*)" \} \]\s*actions = \{ update-props = \{ node\.description = "([^"]*)"',
                                      names.read_text(encoding="utf-8")))
    for language, code in (("french", "fr"), ("japanese", "ja")):
        q1lang.audio_names(q1lang.words(language), str(tmp_path))
        t = load(code)
        want = {"quest1-mic": "audio.mic", "quest1-mic-aec": "audio.micEcho", "quest1-mic-clean": "audio.micClean",
                "quest1-mic-dn-capture": "audio.micClean"}
        assert renamed() == {node: t[key] for node, key in want.items() if t[key] != EN[key]}  # (the same word: no rule)
        text = names.read_text(encoding="utf-8")
        assert text.count('media.name = "%s"' % t["audio.micClean"]) == (2 if t["audio.micClean"] != EN["audio.micClean"] else 0)
        assert text.count("{") == text.count("}") and text.count("[") == text.count("]")
    assert len(renamed()) == 4  # the last one
    assert all((tmp_path / n).read_bytes() == c.encode() for n, c in files.items())
    q1lang.audio_names({**EN, "audio.mic": 'a "quote"'}, str(tmp_path))  # and back, when the language changes; nothing to escape
    assert not names.exists()
    q1lang.audio_names(q1lang.words("french"), str(tmp_path / "none"))  # nothing installed: said, no failure


def test_the_desktops_name_and_the_installers():
    assert "q1lang.py get desktop.name" in read("device/steamos-nested-desktop")
    assert "q1lang.py audio-names" in read("device/holo-audio.sh")
    for script in ("device/holo-steamvr.sh", "device/holo-qam.sh"):
        s = read(script)
        assert "q1lang.py" in s and "/usr/local/lib/q1lang/lang" in s, script
