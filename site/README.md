# The project's web page

Plain HTML, CSS and JavaScript (issue #90), published by GitHub Pages with `.github/workflows/pages.yml` (at each push to
`main` that changes it, or by hand).
Look at it on a PC with `python -m http.server --directory site`.

## Changing it

One page, one address. `index.html` is in English, readable without JavaScript; `lang/<code>.json` are the words of the
other languages, by the keys in the page (`data-i`, `data-i-alt`, `-aria`, `-content`). `theme.js` picks the language
before the page is drawn (`?lang=xx`, else the one chosen in the menu, else the browser's) and `site.js` puts the words
and the app's pictures in. `404.html` sends the old address of a language (`/fr/`) to the page. A new language is a file in
`lang/`, its pictures in `assets/app/<code>/`, a link in the menu and its code in `theme.js` and `404.html`. Nothing to
build:

    python3 -m pytest tests/test_site.py

The published address is in the head of `index.html` (canonical, `og:url`, `og:image`, the JSON-LD), in `sitemap.xml`
and in the link of `404.html`: for a domain of its own, change those.

## Search engines, once published (the maintainer only)

A project page lives under `/Quest1-SteamOS/`, so crawlers never read a `robots.txt` from here: the sitemap has to be
handed to them.

1. Google: in [Search Console](https://search.google.com/search-console) add a property of type "URL prefix" with the
   page's address. To prove it is yours, either put the `<meta name="google-site-verification">` of the
   "HTML tag" method in the head of `index.html`, or drop the file of the "HTML file" method into `site/`. Commit,
   publish, then click Verify.
2. In Search Console, "Sitemaps": submit `sitemap.xml`.
3. Bing: in [Bing Webmaster Tools](https://www.bing.com/webmasters) import the site from Search Console (or verify it
   with its `msvalidate.01` tag, the same way), then check that the sitemap is listed. Bing's index also serves DuckDuckGo, among
   others.

Being listed takes days to weeks and nothing here can force it. A link from the repository's page (its "Website" field)
and from the README helps crawlers find it.
