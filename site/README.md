# The project's web page

Plain HTML, CSS and JavaScript (issue #90), published by GitHub Pages with `.github/workflows/pages.yml` (run by hand).
Look at it on a PC with `python -m http.server --directory site`.

## Changing it

`index.html` is the English page and the source of the other languages, `lang/<code>.json` their words. After a change to
either, write the language pages and the sitemap again and commit them:

    python3 tools/site_build.py
    python3 -m pytest tests/test_site.py

The address the page is published at is `BASE` in `tools/site_build.py`: for a domain of its own, change that line and run
the two commands.

## Search engines, once published (the maintainer only)

A project page lives under `/Quest1-SteamOS/`, so crawlers never read a `robots.txt` from here: the sitemap has to be
handed to them.

1. Google: in [Search Console](https://search.google.com/search-console) add a property of type "URL prefix" with the
   page's address. To prove it is yours, either put the token of the "HTML tag" method in `VERIFY` in
   `tools/site_build.py` (`google-site-verification`), or drop the file of the "HTML file" method into `site/`. Run the
   build, commit, publish, then click Verify.
2. In Search Console, "Sitemaps": submit `sitemap.xml`.
3. Bing: in [Bing Webmaster Tools](https://www.bing.com/webmasters) import the site from Search Console (or verify it
   with `msvalidate.01` in `VERIFY`), then check that the sitemap is listed. Bing's index also serves DuckDuckGo, among
   others.

Being listed takes days to weeks and nothing here can force it. A link from the repository's page (its "Website" field)
and from the README helps crawlers find it.
