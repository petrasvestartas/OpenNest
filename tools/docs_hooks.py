"""Hooks of the website (mkdocs.yml, hooks). No packages needed.

- A heading with { .fold } becomes a closed row; everything down to the next heading or the downloads is inside.
- Pages with such rows need no table of contents.
- REDIRECTS: pages that were joined with another one keep their address.
"""
import os
import re

REDIRECTS = {
    "components/grasshopper1": "install/",
    "components/example_files": "components/",
}
FOLD = re.compile(r'(<h2 [^>]*class="[^"]*\bfold\b[^"]*"[^>]*>.*?</h2>)(.*?)(?=<h2|<div class="files|\Z)', re.S)


def on_page_markdown(markdown, page, **_):
    if re.search(r"^## .*\{ [^}]*\.fold \}$", markdown, re.M):
        page.meta.setdefault("hide", []).append("toc")


def on_page_content(html, **_):
    html = re.sub(r"<table>(?=\s*<thead>\s*<tr>\s*<th>(?:Parameter|Option)</th>)", '<table class="io">', html)   # on a phone these stack
    return FOLD.sub(r'<details class="fold"><summary>\1</summary>\2</details>', html)


def on_post_build(config, **_):
    for old, new in REDIRECTS.items():
        folder = os.path.join(config["site_dir"], *old.split("/"))
        os.makedirs(folder, exist_ok=True)
        to = "../" * (old.count("/") + 1) + new
        with open(os.path.join(folder, "index.html"), "w", encoding="utf-8") as f:
            f.write(f'<!doctype html><meta charset="utf-8"><title>Moved</title><meta http-equiv="refresh" content="0; url={to}">'
                    f'<link rel="canonical" href="{config["site_url"]}{new}"><a href="{to}">This page has moved.</a>\n')
