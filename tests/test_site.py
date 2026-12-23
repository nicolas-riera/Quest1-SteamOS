"""The web page (site/, issue #90): plain files, no broken local link, one outside server (Steam's covers) and no other,
and every language with every string, on a page of its own that a search engine can read."""
import functools
import html.parser
import http.server
import json
import os
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile
import threading
import urllib.parse
import urllib.request
import xml.etree.ElementTree

import pytest

ROOT = pathlib.Path(__file__).resolve().parents[1]
SITE = ROOT / "site"
# the two places outside the site the page asks for something: the games' covers, and the contributors
OUTSIDE = ("https://cdn.cloudflare.steamstatic.com", "https://api.github.com")
MARKS = r'data-i(?:-alt|-aria|-content)?="([^"]+)"'


def text(name):
    return (SITE / name).read_text(encoding="utf-8")


def languages():
    """The languages theme.js offers, English (the page itself) left out."""
    listed = re.search(r"var langs = \[([^\]]+)\]", text("theme.js")).group(1)
    return [code for code in re.findall(r"'([^']+)'", listed) if code != "en"]


def page_names():
    return {"en": "index.html", **{code: f"{code}/index.html" for code in languages()}}


def test_the_language_pages_and_the_sitemap_are_up_to_date():
    done = subprocess.run([sys.executable, str(ROOT / "tools" / "site_build.py"), "--check"], capture_output=True)
    assert done.returncode == 0, done.stdout.decode() + done.stderr.decode()


def test_what_the_pages_load_is_their_own():
    """Links to other sites are fine; what the browser fetches by itself is local, but for those two."""
    for code, name in page_names().items():
        page_text, folder = text(name), (SITE / name).parent
        loaded = re.findall(r'<(?:script|img|source|video|audio|iframe)\b[^>]*?\s(?:src|poster|srcset)="([^"]+)"', page_text)
        loaded += re.findall(r'<link rel="(?:stylesheet|icon|preload)"[^>]*?\shref="([^"]+)"', page_text)
        assert loaded, code
        for ref in loaded:
            assert not ref.startswith(("http:", "https:", "//", "data:")), ref
            assert (folder / ref).is_file(), (code, ref)
    for ref in re.findall(r'url\(["\']?([^"\')]+)', text("style.css")):
        assert (SITE / ref).is_file(), ref
    for script in ("site.js", "theme.js", "people.js"):
        for url in re.findall(r"https?://[^/'\"]+", text(script)):
            # github.com and the avatars' server: people.js only checks that an address starts with them
            assert url in OUTSIDE or script == "people.js", url
        assert not re.search(r"XMLHttpRequest|sendBeacon", text(script)), script


def test_local_links_and_anchors_exist():
    for code, name in page_names().items():
        page_text, folder = text(name), (SITE / name).parent
        ids = re.findall(r'\sid="([^"]+)"', page_text)
        assert len(ids) == len(set(ids)), "an id is used twice"
        assert "top" not in ids  # #top is the browser's own name for the top of a page
        for ref in re.findall(r'<a\b[^>]*?\shref="([^"]+)"', page_text):
            if ref.startswith("#"):
                assert ref == "#top" or ref[1:] in ids, (code, ref)
            elif not ref.startswith("https:"):
                assert (folder / ref).exists(), (code, ref)


def test_every_language_has_every_string():
    keys = set(re.findall(MARKS, text("index.html"))) | {"language"}  # the menu's name, written by site_build.py
    assert sorted(languages()) == sorted(p.stem for p in (SITE / "lang").glob("*.json"))
    for code in languages():
        table = json.loads(text(f"lang/{code}.json"))
        assert set(table) == keys, (code, keys ^ set(table))
        assert all(value.strip() for value in table.values()), code


def test_no_placeholder_is_lost():
    english = dict(re.findall(r'data-i="([^"]+)"[^>]*>([^<]*)<', text("index.html")))
    for code in languages():
        table = json.loads(text(f"lang/{code}.json"))
        for key, value in english.items():
            assert sorted(re.findall(r"\{\w+\}", value)) == sorted(re.findall(r"\{\w+\}", table[key])), (code, key)


def test_the_app_pictures_are_there_in_every_language():
    for code, name in page_names().items():
        pages = re.findall(r'data-app="([^"]+)"', text(name))
        assert pages
        for page in pages:
            for file in (page, page + "-s"):  # the window of a PC, and a narrow one for phones
                assert f"assets/app/{code}/{file}.webp" in text(name), (code, file)
                assert (SITE / f"assets/app/{code}/{file}.webp").is_file(), (code, file)


def test_what_a_search_engine_reads():
    names = page_names()
    urls, alternates, titles = {}, {}, {}
    for code, name in names.items():
        page = text(name)
        assert f'<html lang="{code}">' in page
        assert "noindex" not in page
        assert len(re.findall(r"<h1\b", page)) == 1, code
        assert all(re.search(r'\salt="', img) for img in re.findall(r"<img\b[^>]*>", page)), code
        urls[code] = re.findall(r'<link rel="canonical" href="([^"]+)">', page)
        assert len(urls[code]) == 1, code
        urls[code] = urls[code][0]
        alternates[code] = dict(re.findall(r'<link rel="alternate" hreflang="([^"]+)" href="([^"]+)">', page))
        titles[code] = (re.search(r"<title[^>]*>([^<]+)</title>", page)[1],
                        re.search(r'<meta name="description"[^>]*content="([^"]+)"', page)[1])
        for wanted in ("og:title", "og:description", "og:url", "og:image", "twitter:card"):
            assert f'"{wanted}"' in page, (code, wanted)
        data = json.loads(re.search(r'<script type="application/ld\+json">(.*?)</script>', page)[1])
        assert data["url"] == urls[code] and data["inLanguage"] == code
    base = urls["en"]
    assert base.startswith("https://") and base.endswith("/")
    assert urls == {code: base if code == "en" else f"{base}{code}/" for code in names}
    for code in names:  # every page names every page, itself included, and English for the rest
        assert alternates[code] == {**urls, "x-default": base}, code
    assert len(set(titles.values())) > len(names) // 2  # translated, not copied
    assert (SITE / "assets" / "og.jpg").is_file()
    sitemap = xml.etree.ElementTree.parse(SITE / "sitemap.xml").getroot()
    space = {"s": "http://www.sitemaps.org/schemas/sitemap/0.9", "x": "http://www.w3.org/1999/xhtml"}
    listed = {u.find("s:loc", space).text: {a.get("hreflang"): a.get("href") for a in u.findall("x:link", space)}
              for u in sitemap.findall("s:url", space)}
    assert listed == {urls[code]: {**urls, "x-default": base} for code in names}


@pytest.mark.skipif(not shutil.which("node"), reason="no Node to run people.js")
def test_contributors_are_people_only():
    def c(login, kind="User", **more):
        return dict(login=login, type=kind, contributions=3, html_url=f"https://github.com/{login}",
                    avatar_url="https://avatars.githubusercontent.com/u/1?v=4", **more)

    listed = [c("someone"), c("claude-martin"), c("geminid"), c("Claude"), c("copilot"), c("Copilot", "Bot"),
              c("codex"), c("gemini-code-assist"), c("cursoragent"), c("dependabot[bot]", "Bot"), c("release-bot"),
              c("ghost", "Anonymous"), dict(c("elsewhere"), html_url="javascript:alert(1)")]
    code = "const f = require(process.argv[1]); console.log(JSON.stringify(f(JSON.parse(process.argv[2])).map(c => c.login)))"
    out = subprocess.run(["node", "-e", code, str(SITE / "people.js"), json.dumps(listed)], capture_output=True, check=True)
    assert json.loads(out.stdout) == ["someone", "claude-martin", "geminid"]


class _Refs(html.parser.HTMLParser):
    """Every address a page points at: pictures, films, fonts, scripts, styles and local links."""

    def __init__(self):
        super().__init__()
        self.found = []

    def handle_starttag(self, tag, attrs):
        for name, value in attrs:
            if name in ("src", "href", "poster", "srcset") and value and not value.startswith(("#", "http:", "https:")):
                self.found.append(value)


@pytest.fixture(scope="module")
def served():
    """The site over HTTP, under a folder as GitHub Pages serves a project's page."""
    with tempfile.TemporaryDirectory() as root:
        shutil.copytree(SITE, pathlib.Path(root) / "Quest1-SteamOS")

        class Quiet(http.server.SimpleHTTPRequestHandler):
            def log_message(self, *args):
                pass

        class Server(http.server.ThreadingHTTPServer):
            request_queue_size = 128

        with Server(("127.0.0.1", 0), functools.partial(Quiet, directory=root)) as server:
            threading.Thread(target=server.serve_forever, daemon=True).start()
            yield f"http://127.0.0.1:{server.server_address[1]}/Quest1-SteamOS/"
            server.shutdown()


def test_every_page_gets_everything_it_points_at(served):
    """Each language's page over HTTP: every picture, film, font, script and link answers 200 with something in it."""
    seen = {}

    def fetch(url):
        if url not in seen:
            with urllib.request.urlopen(url, timeout=10) as answer:  # a 404 raises
                seen[url] = (answer.status, answer.read())
        return seen[url]

    fonts = [served + ref for ref in re.findall(r'url\(["\']?([^"\')]+)', text("style.css"))]
    assert fonts
    for code, name in page_names().items():
        page = served + name
        parser = _Refs()
        parser.feed(fetch(page)[1].decode("utf-8"))
        assert parser.found, code
        for url in [urllib.parse.urljoin(page, ref) for ref in parser.found] + fonts:
            status, body = fetch(url)
            assert status == 200 and body, (code, url)
            if url.endswith(".webp"):
                assert body[:4] == b"RIFF" and body[8:12] == b"WEBP", (code, url)


def _chrome():
    for name in ("google-chrome", "chromium", "chromium-browser", "chrome"):
        if shutil.which(name):
            return shutil.which(name)
    for path in (r"C:\Program Files\Google\Chrome\Application\chrome.exe",
                 "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome"):
        if os.path.isfile(path):
            return path
    return None


@pytest.mark.skipif(not (_chrome() and shutil.which("node")), reason="needs Chrome and Node (22 or later)")
@pytest.mark.skipif(bool(os.environ.get("CI")) and not sys.platform.startswith("linux"),
                    reason="Chrome on GitHub's macOS and Windows machines takes over 10 minutes for it; Linux's does it")
def test_every_picture_shows_in_a_browser(served):
    """tests/site_browser.mjs opens each language's page in Chrome: no picture without a size, no film or font that fails."""
    done = subprocess.run(["node", str(ROOT / "tests" / "site_browser.mjs"), _chrome(), served, *page_names().values()],
                          capture_output=True, timeout=600)
    if done.returncode == 77:
        pytest.skip("this Node has no WebSocket")
    assert done.returncode == 0, done.stdout.decode(errors="replace")[-4000:]
