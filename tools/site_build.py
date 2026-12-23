#!/usr/bin/env python3
"""The web page's language pages and sitemap (site/, issue #90).

`site/index.html` is the English page and the source of the others: every text in it carries a key (`data-i`, or
`data-i-alt`, `-aria`, `-content` for an attribute) that `site/lang/<code>.json` translates. Each language gets its own
page with the words already in it, at `site/<code>/index.html`, so that a search engine reads them. This writes those
pages, the parts of the English one that list them (the `<!-- seo -->` and `<!-- languages -->` blocks) and
`site/sitemap.xml`. The results are committed: run it after any change to index.html or a language file.

    python3 tools/site_build.py          write
    python3 tools/site_build.py --check  say what is out of date, write nothing (tests/test_site.py)
"""
import html
import json
import pathlib
import re
import sys

# Where the page is published. A domain of its own later is a change of this line (then run this again).
BASE = "https://nicolas-riera.github.io/Quest1-SteamOS/"
# The proofs of ownership the search engines ask for, when the maintainer has them (site/README.md).
VERIFY = {"google-site-verification": "", "msvalidate.01": ""}

SITE = pathlib.Path(__file__).resolve().parents[1] / "site"
NAMES = {
    "en": "English", "bg": "Български", "cs": "Čeština", "da": "Dansk", "de": "Deutsch", "el": "Ελληνικά",
    "es": "Español (España)", "es-419": "Español (Latinoamérica)", "fi": "Suomi", "fr": "Français", "hu": "Magyar",
    "id": "Bahasa Indonesia", "it": "Italiano", "ja": "日本語", "ko": "한국어", "nb": "Norsk", "nl": "Nederlands",
    "pl": "Polski", "pt": "Português (Portugal)", "pt-BR": "Português (Brasil)", "ro": "Română", "ru": "Русский",
    "sv": "Svenska", "th": "ไทย", "tr": "Türkçe", "uk": "Українська", "vi": "Tiếng Việt", "zh-CN": "简体中文",
    "zh-TW": "繁體中文",
}
ATTRIBUTES = (("data-i-alt", "alt"), ("data-i-aria", "aria-label"), ("data-i-content", "content"))


def address(code):
    return BASE if code == "en" else f"{BASE}{code}/"


def block(page, name, content):
    """Replaces what stands between <!-- name --> and <!-- /name -->."""
    new, count = re.subn(rf"(<!-- {name} -->).*?(<!-- /{name} -->)", lambda m: m[1] + content + m[2], page, flags=re.S)
    if count != 1:
        raise SystemExit(f"index.html: no <!-- {name} --> block")
    return new


def translate(page, table):
    def text(m):
        return m[1] + html.escape(table[m[3]], quote=False) + m[4]

    page = re.sub(r'(<(\w+)[^<>]*\sdata-i="([^"]+)"[^<>]*>)[^<]*(</\2>)',
                  lambda m: m[1] + html.escape(table[m[3]], quote=False) + m[4], page)

    def tag(m):
        out = m[0]
        for mark, name in ATTRIBUTES:
            key = re.search(rf'\s{mark}="([^"]+)"', out)
            if key:
                value = html.escape(table[key[1]], quote=True)
                out = re.sub(rf'(\s{name}=")[^"]*(")', lambda a: a[1] + value + a[2], out, count=1)
        return out

    return re.sub(r"<[a-z][^<>]*\sdata-i-(?:alt|aria|content)=[^<>]*>", tag, page)


def words(page):
    """The English words of the page, by key."""
    found = {m[2]: html.unescape(m[3]) for m in re.finditer(r'<(\w+)[^<>]*\sdata-i="([^"]+)"[^<>]*>([^<]*)</\1>', page)}
    for m in re.finditer(r"<[a-z][^<>]*\sdata-i-(?:alt|aria|content)=[^<>]*>", page):
        for mark, name in ATTRIBUTES:
            key = re.search(rf'\s{mark}="([^"]+)"', m[0])
            if key:
                found[key[1]] = html.unescape(re.search(rf'\s{name}="([^"]*)"', m[0])[1])
    found.setdefault("language", "Language")
    return found


def head(code, codes, table):
    e = lambda text: html.escape(text, quote=True)
    lines = [f'<link rel="canonical" href="{address(code)}">']
    lines += [f'<link rel="alternate" hreflang="{c}" href="{address(c)}">' for c in codes]
    lines.append(f'<link rel="alternate" hreflang="x-default" href="{address("en")}">')
    for name, value in (("og:type", "website"), ("og:site_name", "Quest1-SteamOS"), ("og:title", table["title"]),
                        ("og:description", table["desc"]), ("og:url", address(code)), ("og:image", BASE + "assets/og.jpg"),
                        ("og:image:width", "1200"), ("og:image:height", "630"), ("og:image:alt", table["f1-t"]),
                        ("og:locale", code.replace("-", "_"))):
        lines.append(f'<meta property="{name}" content="{e(value)}">')
    lines.append('<meta name="twitter:card" content="summary_large_image">')
    if code == "en":
        lines += [f'<meta name="{name}" content="{e(token)}">' for name, token in VERIFY.items() if token]
    data = {"@context": "https://schema.org", "@type": "WebSite", "name": "Quest1-SteamOS", "url": address(code),
            "description": table["desc"], "inLanguage": code}
    lines.append('<script type="application/ld+json">' + json.dumps(data, ensure_ascii=False).replace("<", "\\u003c")
                 + "</script>")
    return "\n" + "\n".join(lines) + "\n"


def menu(code, codes, table):
    """The languages as plain links, from the page of `code`."""
    up = "" if code == "en" else "../"
    links = []
    for c in codes:
        href = (up or "./") if c == "en" else f"{up}{c}/"
        current = ' aria-current="page"' if c == code else ""
        links.append(f'<a href="{href}" lang="{c}" hreflang="{c}" data-lang="{c}"{current}>{NAMES[c]}</a>')
    label = html.escape(f'{table["language"]}: {NAMES[code]}', quote=True)
    return (f'<details class="lang"><summary aria-label="{label}"><span>{NAMES[code]}</span></summary>'
            f'<div>{"".join(links)}</div></details>')


def pages():
    """Every generated file, by its path under site/."""
    source = (SITE / "index.html").read_text(encoding="utf-8")
    source = block(block(source, "seo", ""), "languages", "")
    codes = ["en"] + sorted(p.stem for p in (SITE / "lang").glob("*.json"))
    english = words(source)
    out = {}
    for code in codes:
        table = english if code == "en" else json.loads((SITE / f"lang/{code}.json").read_text(encoding="utf-8"))
        page = source
        if code != "en":
            page = translate(page, table)
            page = page.replace('<html lang="en">', f'<html lang="{code}">', 1)
            page = page.replace("assets/app/en/", f"assets/app/{code}/")
            # the page is one folder down: its own files are one folder up
            page = re.sub(r'(\s(?:src|href|srcset|poster)=")(?!https?:|#|\.\./)([^"]+")', r"\1../\2", page)
        page = block(page, "seo", head(code, codes, table))
        page = block(page, "languages", menu(code, codes, table))
        out["index.html" if code == "en" else f"{code}/index.html"] = page
    urls = []
    for code in codes:
        links = "".join(f'\n    <xhtml:link rel="alternate" hreflang="{c}" href="{address(c)}"/>' for c in codes)
        links += f'\n    <xhtml:link rel="alternate" hreflang="x-default" href="{address("en")}"/>'
        urls.append(f"  <url>\n    <loc>{address(code)}</loc>{links}\n  </url>")
    out["sitemap.xml"] = ('<?xml version="1.0" encoding="UTF-8"?>\n'
                          '<urlset xmlns="http://www.sitemaps.org/schemas/sitemap/0.9" xmlns:xhtml="http://www.w3.org/1999/xhtml">\n'
                          + "\n".join(urls) + "\n</urlset>\n")
    return out


def main(argv):
    check, stale = "--check" in argv, []
    for name, content in pages().items():
        path = SITE / name
        if path.is_file() and path.read_text(encoding="utf-8") == content:
            continue
        stale.append(name)
        if not check:
            path.parent.mkdir(exist_ok=True)
            path.write_text(content, encoding="utf-8", newline="\n")
    if check and stale:
        print("out of date (run python3 tools/site_build.py):", ", ".join(stale))
        return 1
    if not check:
        print(f"{len(stale)} file(s) written")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
