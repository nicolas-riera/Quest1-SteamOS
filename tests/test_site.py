"""The web page (site/, issue #90): plain files, no broken local link, one outside server (Steam's covers) and no other,
and one page that changes its language by script, with every string in every language."""
import functools
import html.parser
import http.server
import json
import math
import os
import pathlib
import re
import shutil
import statistics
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


def test_what_the_page_loads_is_its_own():
    """Links to other sites are fine; what the browser fetches by itself is local, but for those two."""
    page = text("index.html")
    loaded = re.findall(r'<(?:script|img|source|video|audio|iframe)\b[^>]*?\s(?:src|poster|srcset)="([^"]+)"', page)
    loaded += re.findall(r'<link rel="(?:stylesheet|icon|preload)"[^>]*?\shref="([^"]+)"', page)
    assert loaded
    for ref in loaded:
        assert not ref.startswith(("http:", "https:", "//", "data:")), ref
        assert (SITE / ref).is_file(), ref
    for ref in re.findall(r'url\(["\']?([^"\')]+)', text("style.css")):
        assert (SITE / ref).is_file(), ref
    for script in ("site.js", "theme.js", "people.js"):
        for url in re.findall(r"https?://[^/'\"]+", text(script)):
            # github.com and the avatars' server: people.js only checks that an address starts with them
            assert url in OUTSIDE or script == "people.js", url
        assert not re.search(r"XMLHttpRequest|sendBeacon", text(script)), script


def test_local_links_and_anchors_exist():
    page = text("index.html")
    ids = re.findall(r'\sid="([^"]+)"', page)
    assert len(ids) == len(set(ids)), "an id is used twice"
    assert "top" not in ids  # #top is the browser's own name for the top of a page
    for ref in re.findall(r'<a\b[^>]*?\shref="([^"]+)"', page):
        if ref.startswith("#"):
            assert ref == "#top" or ref[1:] in ids, ref
        elif not ref.startswith(("https:", "?lang=")):
            assert (SITE / ref).exists(), ref


def test_nothing_is_left_of_the_pages_per_language():
    for code in languages() + ["en"]:
        assert not (SITE / code).exists(), code
    assert sorted(p.name for p in SITE.glob("*.html")) == ["404.html", "index.html"]
    assert 'rel="alternate"' not in text("index.html")
    assert not (ROOT / "tools" / "site_build.py").exists()


def test_the_menu_and_the_old_addresses_have_every_language():
    menu = re.findall(r'<a href="\?lang=([\w-]+)" lang="([\w-]+)" data-lang="([\w-]+)"', text("index.html"))
    assert all(a == b == c for a, b, c in menu)
    assert [code for code, _, _ in menu] == ["en"] + languages()
    listed = re.search(r"var langs = \[([^\]]+)\]", text("404.html")).group(1)
    assert re.findall(r"'([^']+)'", listed) == languages()


def test_every_language_has_every_string():
    keys = set(re.findall(MARKS, text("index.html"))) | {"language"}  # the menu's name, asked for by site.js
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
    pages = re.findall(r'data-app="([^"]+)"', text("index.html"))
    assert pages
    for code in ["en"] + languages():
        for page in pages:
            for file in (page, page + "-s"):  # the window of a PC, and a narrow one for phones
                assert (SITE / f"assets/app/{code}/{file}.webp").is_file(), (code, file)


def test_what_a_search_engine_reads():
    page = text("index.html")
    assert '<html lang="en">' in page
    assert "noindex" not in page
    assert len(re.findall(r"<h1\b", page)) == 1
    assert all(re.search(r'\salt="', img) for img in re.findall(r"<img\b[^>]*>", page))
    urls = re.findall(r'<link rel="canonical" href="([^"]+)">', page)
    assert len(urls) == 1
    base = urls[0]
    assert base.startswith("https://") and base.endswith("/")
    for wanted in ("og:title", "og:description", "og:url", "og:image", "twitter:card"):
        assert f'"{wanted}"' in page, wanted
    assert f'<meta property="og:url" content="{base}">' in page
    data = json.loads(re.search(r'<script type="application/ld\+json">(.*?)</script>', page)[1])
    assert data["url"] == base and data["inLanguage"] == "en"
    assert (SITE / "assets" / "og.jpg").is_file()
    sitemap = xml.etree.ElementTree.parse(SITE / "sitemap.xml").getroot()
    assert [loc.text for loc in sitemap.iter("{http://www.sitemaps.org/schemas/sitemap/0.9}loc")] == [base]


def test_the_downloads_are_the_files_of_a_release():
    """One button a file that a release publishes (tools/ci/releases.py), always of the last one; the README names no other."""
    source = (SITE.parent / "tools/ci/releases.py").read_text(encoding="utf-8")
    files = set(re.findall(r'"([^"]+)": \(', source[source.index("APPS = {"):source.index("}", source.index("APPS = {"))]))
    assert len(files) == 4
    last = r"https://github\.com/nicolas-riera/Quest1-SteamOS/releases/latest/download/([\w.-]+)"
    page = text("index.html")
    buttons = re.search(r'<p class="actions" id="versions">(.*?)</p>', page, re.S)[1]
    assert sorted(re.findall('href="' + last + '"', buttons)) == sorted(files)
    assert '<a class="btn primary" href="#get" data-i="dl">' in page  # the way there, at the top
    assert set(re.findall(last, (SITE.parent / "README.md").read_text(encoding="utf-8"))) <= files


# theme.js with a made-up browser: what it picks, what it keeps, what it leaves in the address
_THEME = """
const [file, cases] = [process.argv[1], JSON.parse(process.argv[2])];
const source = require('fs').readFileSync(file, 'utf8');
console.log(JSON.stringify(cases.map((c) => {
  const store = c.stored ? { 'q1-lang': c.stored } : {};
  const root = { lang: 'en', dataset: {}, classList: { add() {}, remove() {} } };
  let address = null;
  const storage = { getItem: (k) => { if (c.private) throw 0; return store[k] || null; },
                    setItem: (k, v) => { if (c.private) throw 0; store[k] = v; } };
  new Function('document', 'navigator', 'localStorage', 'location', 'history', 'addEventListener', 'setTimeout', 'scrollTo', source)(
    { documentElement: root }, { languages: c.browser || [] }, storage,
    { search: c.search || '', hash: c.hash || '', pathname: '/Quest1-SteamOS/' },
    { replaceState: (a, b, url) => { address = url; } }, () => {}, () => {}, () => {});
  return { lang: root.dataset.lang, kept: store['q1-lang'] || null, address };
})));
"""


@pytest.mark.skipif(not shutil.which("node"), reason="no Node to run theme.js")
def test_which_language_is_picked():
    def browser(*tags):
        return {"browser": list(tags)}

    cases = [(browser(tag), want) for tag, want in (
        ("fr-FR", "fr"), ("de", "de"), ("es-ES", "es"), ("es", "es"), ("es-MX", "es-419"), ("es-419", "es-419"),
        ("pt-BR", "pt-BR"), ("pt-PT", "pt"), ("zh", "zh-CN"), ("zh-Hans-CN", "zh-CN"), ("zh-TW", "zh-TW"),
        ("zh-Hant", "zh-TW"), ("zh-HK", "zh-TW"), ("nb-NO", "nb"), ("no", "nb"), ("nn-NO", "nb"), ("ja-JP", "ja"),
        ("xx", "en"), ("en-US", "en"))]
    cases += [(browser("xx", "de-AT"), "de"), ({}, "en"), ({"stored": "ja", "browser": ["fr"]}, "ja"),
              ({"stored": "en", "browser": ["fr"]}, "en"), ({"stored": "zz", "browser": ["fr"]}, "fr"),
              ({"private": True, "browser": ["fr"]}, "fr"), ({"search": "?lang=de", "stored": "ja"}, "de"),
              ({"search": "?lang=zz", "stored": "ja", "browser": ["fr"]}, "en"),
              ({"search": "?a=1&lang=zh-TW&b=2", "hash": "#faq"}, "zh-TW")]
    done = subprocess.run(["node", "-e", _THEME, str(SITE / "theme.js"), json.dumps([c for c, _ in cases])],
                          capture_output=True, check=True)
    got = json.loads(done.stdout)
    for (case, want), result in zip(cases, got):
        assert result["lang"] == want, case
    assert got[-3] == {"lang": "de", "kept": "de", "address": "/Quest1-SteamOS/"}
    assert got[-2] == {"lang": "en", "kept": "ja", "address": "/Quest1-SteamOS/"}
    assert got[-1]["address"] == "/Quest1-SteamOS/?a=1&b=2#faq"


@pytest.mark.skipif(not shutil.which("node"), reason="no Node to run 404.html")
def test_old_addresses_lead_to_the_page():
    code = """
const script = require('fs').readFileSync(process.argv[1], 'utf8').split('<script>')[1].split('</script>')[0];
console.log(JSON.stringify(JSON.parse(process.argv[2]).map((pathname) => {
  let to = null;
  new Function('location', script)({ pathname, hash: '#faq', replace: (url) => { to = url; } });
  return to;
})));
"""
    old = [f"/Quest1-SteamOS/{c}/" for c in languages()]
    others = ["/Quest1-SteamOS/fr", "/Quest1-SteamOS/pt-BR/index.html", "/Quest1-SteamOS/nothing/", "/Quest1-SteamOS/fr/x.png"]
    done = subprocess.run(["node", "-e", code, str(SITE / "404.html"), json.dumps(old + others)], capture_output=True, check=True)
    assert json.loads(done.stdout) == [f"/Quest1-SteamOS/?lang={c}#faq" for c in languages()] + [
        "/Quest1-SteamOS/?lang=fr#faq", "/Quest1-SteamOS/?lang=pt-BR#faq", None, None]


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


def test_the_page_gets_everything_it_points_at(served):
    """The page over HTTP: every picture, film, font, script, link and language file answers 200 with something in it."""
    seen = {}

    def fetch(url):
        if url not in seen:
            with urllib.request.urlopen(url, timeout=10) as answer:  # a 404 raises
                seen[url] = (answer.status, answer.read())
        return seen[url]

    fonts = [served + ref for ref in re.findall(r'url\(["\']?([^"\')]+)', text("style.css"))]
    assert fonts
    parser = _Refs()
    parser.feed(fetch(served)[1].decode("utf-8"))
    assert parser.found
    spoken = [served + f"lang/{code}.json" for code in languages()]
    shots = [served + f"assets/app/{code}/{page}{size}.webp" for code in languages()
             for page in re.findall(r'data-app="([^"]+)"', text("index.html")) for size in ("", "-s")]
    for url in [urllib.parse.urljoin(served, ref) for ref in parser.found] + fonts + spoken + shots:
        status, body = fetch(url)
        assert status == 200 and body, url
        if url.endswith(".webp"):
            assert body[:4] == b"RIFF" and body[8:12] == b"WEBP", url

def test_moving_dashes_loop_without_a_jump():
    """The offset a cycle moves by and the outline's pathLength are whole numbers of each dash pattern."""
    css, page = text("style.css"), text("index.html")
    moved = int(re.search(r"@keyframes dash \{ to \{ stroke-dashoffset: -(\d+); \} \}", css).group(1))
    rules = re.findall(r"\.(\w+) \{[^}]*stroke-dasharray: (\d+) (\d+); animation: dash ", css)
    assert len(rules) == css.count("animation: dash ")
    for name, dash, gap in rules:
        period = int(dash) + int(gap)
        assert moved % period == 0, name
        # the class is on the outline or on the group around it
        length = re.search(r'class="%s"(?:>\s*<\w+)?[^>]*?\spathLength="(\d+)"' % name, page)
        assert length and int(length.group(1)) % period == 0, name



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
    """tests/site_browser.mjs opens the page in each language in Chrome: no picture without a size, no film or font that
    fails."""
    done = subprocess.run(["node", str(ROOT / "tests" / "site_browser.mjs"), _chrome(), served, "en", *languages()],
                          capture_output=True, timeout=600)
    if done.returncode == 77:
        pytest.skip("this Node has no WebSocket")
    assert done.returncode == 0, done.stdout.decode(errors="replace")[-4000:]


@pytest.mark.skipif(not shutil.which("node"), reason="no Node to run site.js")
def test_a_new_contributor_is_seen_at_the_next_visit():
    """2026-12-25: the list was kept for 6 hours without asking GitHub, and somebody new was not on the page."""
    text = (SITE / "site.js").read_text(encoding="utf-8")
    start = text.index("(function () {\n    var kept = null;")
    block = text[start:text.index("})();", start) + 5]
    code = """
      const q1People = require(process.argv[1]), [block, minutes, answers] = [process.argv[2], +process.argv[3], process.argv[4] === 'yes'];
      const who = (n) => ({ login: n, type: 'User', html_url: 'https://github.com/' + n, avatar_url: 'https://avatars.githubusercontent.com/' + n, contributions: 1 });
      let folk = [], stored = JSON.stringify({ at: Date.now() - minutes * 60e3, list: [who('old')] }), asked = 0;
      const shown = [], show = (l) => { folk = q1People(l); shown.push(folk.map((c) => c.login).join()); };
      const localStorage = { getItem: () => stored, setItem: (k, v) => { stored = v; } };
      const fetch = () => { asked++; return Promise.resolve({ ok: answers, json: () => [who('old'), who('new')] }); };
      eval(block);
      setTimeout(() => console.log(JSON.stringify([asked, shown, JSON.parse(stored).list.length])), 20);"""

    def visit(minutes, answers="yes"):
        out = subprocess.run(["node", "-e", code, str(SITE / "people.js"), block, str(minutes), answers], capture_output=True, check=True)
        return json.loads(out.stdout)

    assert visit(10) == [1, ["old", "old,new"], 2]  # what was kept at once, then the new list
    assert visit(1) == [0, ["old"], 1]  # GitHub allows 60 requests an hour to an address
    assert visit(10, "no") == [1, ["old"], 1]  # it does not answer: what was kept stays


@pytest.mark.skipif(not shutil.which("node"), reason="no Node to run people.js")
def test_the_contributors_are_a_cloud():
    """2026-12-25: one bubble per cell of a grid read as an aligned list."""
    counts, widths = (1, 2, 8, 25, 60), (360, 768, 1240, 1920)
    code = """
      const place = require(process.argv[1]).place, out = [];
      for (const n of JSON.parse(process.argv[2])) for (const width of JSON.parse(process.argv[3])) {
        const people = Array.from({ length: n }, (_, i) => ({ login: (i % 7 === 3 ? 'a-very-long-github-user-name-' : 'dev') + i * 7919,
          contributions: Math.round(1900 / Math.pow(i + 1, 2)) + 1 }));
        const board = width - 2 * Math.min(Math.max(18, width * .06), 40) - (width > 1200 ? width - 1200 : 0);
        out.push([n, board, place(people, board), place(people, board)]);
      }
      console.log(JSON.stringify(out));"""
    out = subprocess.run(["node", "-e", code, str(SITE / "people.js"), json.dumps(counts), json.dumps(widths)],
                         capture_output=True, check=True)

    def shapes(a):  # the round picture, and the name under it (8 px below, a line of 22)
        r, middle = a["size"] / 2, a["x"] + a["box"] / 2
        return (middle, a["y"] + r, r), (middle - a["name"] / 2, a["y"] + a["size"] + 8, a["name"], 22)

    def apart(a, b):  # the smallest distance between two bubbles
        (ax, ay, ar), al = shapes(a)
        (bx, by, br), bl = shapes(b)

        def to_name(x, y, name):
            left, top, w, h = name
            return math.hypot(max(left - x, 0, x - left - w), max(top - y, 0, y - top - h))

        names = math.hypot(max(al[0] - bl[0] - bl[2], bl[0] - al[0] - al[2], 0), max(al[1] - bl[1] - 22, bl[1] - al[1] - 22, 0))
        return min(math.hypot(ax - bx, ay - by) - ar - br, to_name(ax, ay, bl) - ar, to_name(bx, by, al) - br, names)

    for n, width, cloud, again in json.loads(out.stdout):
        at, which = cloud["at"], f"{n} people, {width} px"
        assert cloud == again and len(at) == n, which
        sizes = [a["size"] for a in at]
        assert sizes == sorted(sizes, reverse=True) and (n < 8 or sizes[0] > sizes[-1] * 1.4), which
        for a in at:  # inside the board, the float's 4 px too
            assert a["x"] >= 4 - 1e-6 and a["x"] + a["box"] <= width - 4 + 1e-6, which
            assert a["y"] >= 4 and a["y"] + a["size"] + 30 <= cloud["height"] - 4, which
        # two neighbours float 4 px each, one up while the other goes down
        assert all(apart(a, b) >= 8 for i, a in enumerate(at) for b in at[i + 1:]), which
        assert cloud["height"] <= 24 + sum(a["size"] + 70 for a in at), which
        if n >= 8:
            # not in rows: most pictures have a height of their own (to 10 px), no wide empty band crosses the cloud
            # to side, and the gaps from one middle to the next across the board differ
            assert len({round((a["y"] + a["size"] / 2) / 10) for a in at}) >= min(n / 2, cloud["height"] / 20), which
            low = 0
            for a in sorted(at, key=lambda a: a["y"]):
                assert not low or a["y"] <= low + 40, which
                low = max(low, a["y"] + a["size"] + 30)
            across = sorted(a["x"] + a["box"] / 2 for a in at)
            steps = [b - a for a, b in zip(across, across[1:])]
            assert statistics.pstdev(steps) > .4 * statistics.mean(steps), which
