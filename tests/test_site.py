"""The web page (site/, issue #90): plain files that ask nothing of another server, and no broken local link."""
import pathlib
import re

SITE = pathlib.Path(__file__).resolve().parents[1] / "site"


def text(name):
    return (SITE / name).read_text(encoding="utf-8")


def test_nothing_is_loaded_from_outside():
    """Links to other sites are fine; what the browser fetches by itself (scripts, styles, pictures, fonts) is local."""
    html = text("index.html")
    loaded = re.findall(r'<(?:script|img|source|video|audio|iframe)\b[^>]*?\ssrc="([^"]+)"', html)
    loaded += re.findall(r'<link\b[^>]*?\shref="([^"]+)"', html)
    loaded += re.findall(r'url\(["\']?([^"\')]+)', text("style.css"))
    assert loaded
    for ref in loaded:
        assert not ref.startswith(("http:", "https:", "//", "data:")), ref
        assert (SITE / ref).is_file(), ref
    for script in ("site.js", "theme.js"):
        assert not re.search(r"https?://|\bfetch\(|XMLHttpRequest|sendBeacon", text(script)), script


def test_local_links_and_anchors_exist():
    html = text("index.html")
    ids = re.findall(r'\sid="([^"]+)"', html)
    assert len(ids) == len(set(ids)), "an id is used twice"
    for ref in re.findall(r'href="([^"]+)"', html):
        if ref.startswith("#"):
            assert ref[1:] in ids, ref
        elif not ref.startswith("https:"):
            assert (SITE / ref).is_file(), ref
