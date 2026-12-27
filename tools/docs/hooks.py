"""Hooks of the website (mkdocs.yml, hooks). No packages needed.

- Scripts and style sheets get a mark of their contents (?1a2b3c4d), so that no browser keeps an old one.
- REDIRECTS: pages that were joined with another one keep their address.
"""

import hashlib
import os
import re

REDIRECTS = {
    "components/grasshopper1": "install/",
    "components/example_files": "components/",
}
MARK = {}


def on_config(config, **_):
    files = [
        os.path.join(d, f)
        for name in ("javascripts", "stylesheets")
        for d, _, fs in os.walk(os.path.join(config["docs_dir"], name))
        for f in fs
    ]
    MARK["mark"] = hashlib.sha1(b"".join(open(f, "rb").read() for f in sorted(files))).hexdigest()[
        :8
    ]


def on_post_page(output, **_):
    return re.sub(
        r'((?:src|href)="[^":?]*(?:javascripts|stylesheets)/[\w.-]+\.(?:js|css))"',
        rf'\1?{MARK["mark"]}"',
        output,
    )


def on_page_content(html, **_):
    return re.sub(
        r"<table>(?=\s*<thead>\s*<tr>\s*<th>(?:Parameter|Option)</th>)", '<table class="io">', html
    )  # on a phone these stack


def on_post_build(config, **_):
    for old, new in REDIRECTS.items():
        folder = os.path.join(config["site_dir"], *old.split("/"))
        os.makedirs(folder, exist_ok=True)
        to = "../" * (old.count("/") + 1) + new

        with open(os.path.join(folder, "index.html"), "w", encoding="utf-8") as f:
            f.write(
                f'<!doctype html><meta charset="utf-8"><title>Moved</title><meta http-equiv="refresh" content="0; url={to}">'
                f'<link rel="canonical" href="{config["site_url"]}{new}"><a href="{to}">This page has moved.</a>\n'
            )
