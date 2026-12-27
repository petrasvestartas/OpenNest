#!/usr/bin/env python3
"""Numbers, chart and world map of the website's front page from the food4Rhino download list.

    python3 tools/docs/download_stats.py LIST.csv        columns: email, #downloads, Last download

Writes only totals into docs/index.md and docs/assets/world_downloads.svg. The list holds the addresses of users:
it never goes into the repository, and this script prints no address.
"""

import collections
import csv
import math
import pathlib
import re
import sys

DOCS = pathlib.Path(__file__).resolve().parents[2] / "docs"
PINK = "#d81b60"
# The countries of the paths in world_downloads.svg, in their order (Natural Earth 1:110m).
COUNTRIES = (
    "fj tz eh ca us kz uz pg id ar cl cd so ke sd td ht do ru bs fk no gl tf tl za ls mx uy br bo pe co pa cr ni hn sv gt bz ve gy sr fr ec "
    "pr jm cu zw bw na sn ml mr bj ne ng cm tg gh ci gn gw lr sl bf cf cg ga gq zm mw mz sz ao bi il lb mg ps gm tn dz jo ae qa kw iq om vu "
    "kh th la mm vn kp kr mn in bd bt np pk af tj kg tm ir sy am se by ua pl at hu md ro lt lv ee de bg gr tr al hr ch lu be nl pt es ie nc "
    "sb nz au lk cn tw it dk uk is az ge ph my bn si fi sk cz er jp py ye sa aq _nc cy ma eg ly et dj _sl ug rw ba mk rs me xk tt ss"
).split()
# Mail services of one country whose address does not end in its letters.
SERVICES = {"qq.com": "cn", "163.com": "cn", "126.com": "cn", "naver.com": "kr"}
SOLD_TO_ALL = {
    "co",
    "me",
    "la",
    "ml",
    "io",
    "tv",
}  # a country only in names of three parts, such as uni.edu.co


def number(n):
    return f"{n:,}".replace(",", "'")


def chart(downloads, users):
    top, base = max(downloads.values()), 294.0
    out = [
        '<svg viewBox="0 0 760 340" class="dlchart" role="img" aria-label="OpenNest downloads and users by year" xmlns="http://www.w3.org/2000/svg">',
        '<line x1="48" y1="294" x2="744" y2="294" stroke="currentColor" stroke-opacity="0.25"/>',
    ]
    years = sorted(downloads)
    step = 696 / len(years)

    for i, year in enumerate(years):
        middle = 48 + step * (i + 0.5)

        for values, left, opacity, size, text in (
            (downloads, -24, "0.85", "9.5", "0.85"),
            (users, 1.5, "0.40", "8.5", "0.55"),
        ):
            h = 254 * values[year] / top
            out.append(
                f'<rect x="{middle + left:.1f}" y="{base - h:.1f}" width="22.5" height="{h:.1f}" rx="2" fill="{PINK}" fill-opacity="{opacity}"/>'
            )
            out.append(
                f'<text x="{middle + left + 11.25:.1f}" y="{base - h - 4:.1f}" text-anchor="middle" font-size="{size}" fill="currentColor" fill-opacity="{text}">{number(values[year])}</text>'
            )

        out.append(
            f'<text x="{middle:.1f}" y="310" text-anchor="middle" font-size="11" fill="currentColor" fill-opacity="0.6">{year}</text>'
        )

    for x, opacity, name in ((48, "0.85", "downloads"), (198, "0.40", "users")):
        out.append(
            f'<rect x="{x}" y="14" width="11" height="11" rx="2" fill="{PINK}" fill-opacity="{opacity}"/>'
        )
        out.append(
            f'<text x="{x + 16}" y="23" font-size="12" fill="currentColor" fill-opacity="0.75">{name}</text>'
        )

    return "\n".join(out + ["</svg>"])


def replace_once(text, pattern, new):
    text, n = re.subn(pattern, lambda _: new, text, flags=re.S)

    if n != 1:
        raise SystemExit(f"{n} places instead of one for {pattern}")

    return text


def main(path):
    downloads, users, countries, known, last = (
        collections.Counter(),
        collections.Counter(),
        collections.Counter(),
        0,
        "",
    )

    with open(path, newline="", encoding="utf-8") as f:
        for row in csv.DictReader(f):
            n, when = int(row["#downloads"]), row["Last download"]
            downloads[when[:4]] += n
            users[when[:4]] += 1
            last = max(last, when)
            domain = row["email"].strip().lower().split("@")[-1]
            country = SERVICES.get(domain, domain.split(".")[-1])

            if len(country) == 2 and (country not in SOLD_TO_ALL or domain.count(".") > 1):
                countries[country] += n
                known += 1

    everybody = sum(users.values())

    page = DOCS / "index.md"
    text = page.read_text(encoding="utf-8")
    text = replace_once(
        text,
        r"(?<=stat-num\">)[\d']+(?=</span><span class=\"stat-label\">downloads)",
        number(sum(downloads.values())),
    )
    text = replace_once(
        text,
        r"(?<=stat-num\">)[\d']+(?=</span><span class=\"stat-label\">users)",
        number(everybody),
    )
    text = replace_once(
        text, r'<svg viewBox="0 0 760 340" class="dlchart".*?</svg>', chart(downloads, users)
    )
    text = replace_once(
        text,
        r"<figcaption>food4Rhino.*?</figcaption>",
        f"<figcaption>food4Rhino, 2018 to {last[:4]}. Users by year of their last download.</figcaption>",
    )
    text = replace_once(
        text,
        r"<figcaption>By country.*?</figcaption>",
        f"<figcaption>By country, known for {100 * known / everybody:.0f} % of the users.</figcaption>",
    )
    page.write_text(text, encoding="utf-8")

    world = DOCS / "assets" / "world_downloads.svg"
    svg = world.read_text(encoding="utf-8")
    shapes = re.findall(r'<path d="([^"]+)"[^>]*/>', svg)

    if len(shapes) != len(COUNTRIES):
        raise SystemExit("the map has other countries than this script")

    top = max(countries[c] for c in COUNTRIES)
    paths = iter(
        [
            f'<path d="{d}" '
            + (
                f'fill="{PINK}" fill-opacity="{0.18 + 0.77 * math.sqrt(countries[c] / top):.3f}"'
                if countries[c]
                else 'fill="none"'
            )
            + ' stroke="#888" stroke-width="0.3" stroke-opacity="0.45"/>'
            for d, c in zip(shapes, COUNTRIES)
        ]
    )
    world.write_text(
        re.sub(r'<path d="[^"]+"[^>]*/>', lambda _: next(paths), svg), encoding="utf-8"
    )
    print(
        f"{number(sum(downloads.values()))} downloads, {number(everybody)} users, {len(countries)} countries, country known for {100 * known / everybody:.0f} %"
    )


if __name__ == "__main__":
    main(sys.argv[1])
