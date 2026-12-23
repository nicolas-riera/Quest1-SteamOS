"""The web page (site/, issue #90): plain files, no broken local link, one outside server (Steam's covers) and no other,
and every language with every string."""
import json
import pathlib
import re

SITE = pathlib.Path(__file__).resolve().parents[1] / "site"
COVERS = "https://cdn.cloudflare.steamstatic.com"
MARKS = r'data-i(?:-alt|-aria|-content)?="([^"]+)"'


def text(name):
    return (SITE / name).read_text(encoding="utf-8")


def languages():
    """The languages theme.js offers, English (the page itself) left out."""
    listed = re.search(r"var langs = \[([^\]]+)\]", text("theme.js")).group(1)
    return [code for code in re.findall(r"'([^']+)'", listed) if code != "en"]


def test_what_the_page_loads_is_its_own():
    """Links to other sites are fine; what the browser fetches by itself is local, but for the games' covers."""
    html = text("index.html")
    loaded = re.findall(r'<(?:script|img|source|video|audio|iframe)\b[^>]*?\s(?:src|poster)="([^"]+)"', html)
    loaded += re.findall(r'<source\b[^>]*?\ssrcset="([^"]+)"', html)
    loaded += re.findall(r'<link\b[^>]*?\shref="([^"]+)"', html)
    loaded += re.findall(r'url\(["\']?([^"\')]+)', text("style.css"))
    assert loaded
    for ref in loaded:
        assert not ref.startswith(("http:", "https:", "//", "data:")), ref
        assert (SITE / ref).is_file(), ref
    for script in ("site.js", "theme.js"):
        for url in re.findall(r"https?://[^/'\"]+", text(script)):
            assert url == COVERS, url
        assert not re.search(r"XMLHttpRequest|sendBeacon", text(script)), script


def test_local_links_and_anchors_exist():
    html = text("index.html")
    ids = re.findall(r'\sid="([^"]+)"', html)
    assert len(ids) == len(set(ids)), "an id is used twice"
    for ref in re.findall(r'href="([^"]+)"', html):
        if ref.startswith("#"):
            assert ref[1:] in ids, ref
        elif not ref.startswith("https:"):
            assert (SITE / ref).is_file(), ref


def test_every_language_has_every_string():
    keys = set(re.findall(MARKS, text("index.html")))
    assert sorted(languages()) == sorted(p.stem for p in (SITE / "lang").glob("*.json"))
    for code in languages():
        table = json.loads(text(f"lang/{code}.json"))
        assert set(table) == keys, (code, keys ^ set(table))
        assert all(value.strip() for value in table.values()), code


def test_no_placeholder_is_lost():
    html = text("index.html")
    english = dict(re.findall(r'data-i="([^"]+)"[^>]*>([^<]*)<', html))
    for code in languages():
        table = json.loads(text(f"lang/{code}.json"))
        for key, value in english.items():
            assert sorted(re.findall(r"\{\w+\}", value)) == sorted(re.findall(r"\{\w+\}", table[key])), (code, key)


def test_the_app_pictures_are_there_in_every_language():
    pages = re.findall(r'data-app="([^"]+)"', text("index.html"))
    assert pages
    for code in ["en"] + languages():
        for page in pages:
            for name in (page, page + "-s"):  # the window of a PC, and a narrow one for phones
                assert (SITE / f"assets/app/{code}/{name}.webp").is_file(), (code, name)
