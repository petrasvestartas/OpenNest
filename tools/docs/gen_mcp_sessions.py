#!/usr/bin/env python3
"""Turn the recorded talks in docs/assets/mcp/sessions/*.json into docs/_figures/mcp_<id>.html, which docs/mcp.md includes.

    pip install markdown
    python tools/docs/gen_mcp_sessions.py

A talk is a real session of an AI assistant with opennest-mcp. The page holds all of its text and drawings, so it can be
read without a script; docs/javascripts/mcp-replay.js only plays it step by step.
"""

import html
import json
import math
import os
import re

import markdown

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
DATA = os.path.join(ROOT, "docs", "assets", "mcp", "sessions")
OUT = os.path.join(ROOT, "docs", "_figures")
esc = html.escape
FIRST = "shelves"  # the first talk on the page also loads the player

MEANING = {
    "file": "The drawing with the parts.",
    "sheets": "Sheets in stock, filled in this order.",
    "spacing": "Smallest distance between two parts.",
    "sheet_margin": "Smallest distance to the edge of the sheet. If it is missing, the spacing counts.",
    "rotations": "Angles allowed: 1 = never turned, 2 = half turns, 4 = quarter turns. If it is missing, any angle.",
    "units": "Unit of all lengths.",
    "time_limit": "Seconds to search. The solver may end earlier.",
    "solver": "If it is missing, the server chooses.",
    "input_order": "Place the parts in the order of the list.",
    "use_holes": "Small parts may lie in the holes of larger ones.",
    "seed": "Another number gives another layout.",
    "cut_shared_once": "Cut an edge of two parts only once.",
    "output_files": "Files to write.",
}


def num(v):
    return f"{v:.3f}".rstrip("0").rstrip(".") if isinstance(v, float) else str(v)


def md(text):
    text = re.sub(
        r"(?m)^(?!- |\s*$)(.+)\n(?=- )", r"\1\n\n", text
    )  # a list needs an empty line before it
    out = markdown.markdown(text, extensions=["tables"])
    out = out.replace("<table>", '<div class="talk-table"><table class="talk-t">').replace(
        "</table>", "</table></div>"
    )

    return re.sub(r">\s*\n\s*<", "><", out).replace("\n", " ")


def describe_part(p):
    size = (
        f"round, {num(p['diameter'])}"
        if "diameter" in p
        else f"{num(p['width'])} x {num(p['height'])}"
        if "width" in p
        else None
    )

    if not size:
        xs, ys = zip(*(q[:2] for q in p["outline"]))
        shape = "triangle" if len(p["outline"]) == 3 else f"outline with {len(p['outline'])} points"
        size = f"{shape}, {num(max(xs) - min(xs))} x {num(max(ys) - min(ys))}"

    extra = [f"{len(p['holes'])} hole" + "s" * (len(p["holes"]) > 1)] if p.get("holes") else []

    return f"{p.get('name', 'part')}: {', '.join([size, *extra])}" + (
        f", {p['copies']} times" if p.get("copies", 1) > 1 else ""
    )


def settings_table(s):
    rows = []

    for key, value in s.items():
        if key == "parts":
            meaning = "The parts as shapes, with copies."
            value = "; ".join(map(describe_part, value))
        elif key == "sheets":
            meaning = MEANING[key]
            value = "; ".join(
                f"{num(v['width'])} x {num(v['height'])}, {v.get('count', 1)} in stock"
                for v in value
            )
        elif key == "file_options":
            meaning = "Settings of single parts. turn: turn the part first, so that its grain runs like that of the sheet."
            value = "; ".join(
                f"part {v['part']}: "
                + ", ".join(f"{k} {num(w)}" for k, w in v.items() if k != "part")
                for v in value["part_settings"]
            )
        else:
            meaning = MEANING.get(key, "")
            value = (
                "yes"
                if value is True
                else ", ".join(value)
                if isinstance(value, list)
                else num(value)
            )

        rows.append(
            f"<tr><td><code>{esc(key)}</code></td><td>{esc(value)}</td><td>{esc(meaning)}</td></tr>"
        )

    return (
        '<div class="talk-table"><table class="talk-t"><thead><tr><th>Setting</th><th>Value</th><th>Meaning</th></tr></thead><tbody>'
        + "".join(rows)
        + "</tbody></table></div>"
    )


# ---- the drawing ---------------------------------------------------------------------------------


def path(rings, closed=True):
    return "".join(
        "M"
        + "L".join(f"{num(round(x, 1))} {num(round(-y, 1))}" for x, y in r)
        + ("Z" if closed else "")
        for r in rings
    )


def inside(point, ring):
    x, y, hit = *point, False

    for (x1, y1), (x2, y2) in zip(ring, ring[1:] + ring[:1]):
        if (y1 > y) != (y2 > y) and x < (x2 - x1) * (y - y1) / (y2 - y1) + x1:
            hit = not hit

    return hit


def to_line(p, ring):
    best = 1e18

    for (x1, y1), (x2, y2) in zip(ring, ring[1:] + ring[:1]):
        dx, dy = x2 - x1, y2 - y1
        t = max(0, min(1, ((p[0] - x1) * dx + (p[1] - y1) * dy) / ((dx * dx + dy * dy) or 1)))
        best = min(best, math.hypot(p[0] - x1 - t * dx, p[1] - y1 - t * dy))

    return best


def label_spot(kind):
    """A point of a part with much room around it, near its middle, and that room."""
    ring, holes = kind["outline"], kind.get("holes", [])
    xs, ys = zip(*ring)
    middle, found = ((min(xs) + max(xs)) / 2, (min(ys) + max(ys)) / 2), []

    if len(ring) == 3:
        middle = sum(xs) / 3, sum(ys) / 3

    for i in range(1, 32):
        for j in range(1, 32):
            p = (min(xs) + (max(xs) - min(xs)) * i / 32, min(ys) + (max(ys) - min(ys)) * j / 32)

            if inside(p, ring) and not any(inside(p, h) for h in holes):
                room = min(to_line(p, r) for r in [ring, *holes])
                found.append((room, p))

    most = max(room for room, _ in found)

    return min((f for f in found if f[0] > 0.75 * most), key=lambda f: math.dist(f[1], middle))


def drawing(layout, use, names, stacked=False):
    """One SVG for each sheet in use. Parts are drawn once and placed with <use>."""
    kinds = layout["kinds"]
    spots = [label_spot(k) for k in kinds]
    short = all(
        len(k["name"]) <= 4 for k in kinds
    )  # the server writes short names on the parts, too
    cols = 2 if len(use) > 1 and not stacked else 1
    widest = max(layout["sheets"][s["sheet"] - 1]["width"] for s in use)
    total = sum(layout["sheets"][s["sheet"] - 1]["width"] for s in use)
    out = []

    for n, u in enumerate(use):
        sheet = layout["sheets"][u["sheet"] - 1]
        w, h = sheet["width"], sheet["height"]
        body = []
        here = [(i, p) for i, p in enumerate(layout["placed"]) if p["sheet"] == u["sheet"]]

        for i, p in here:
            k, (room, (cx, cy)) = kinds[p["part"] - 1], spots[p["part"] - 1]
            a = math.radians(p["angle"])
            lx, ly = (
                cx * math.cos(a) - cy * math.sin(a) + p["x"],
                cx * math.sin(a) + cy * math.cos(a) + p["y"],
            )
            size = min(room * 1.1, widest * 0.026 * (1.6 if cols == 2 or stacked else 1))
            place = f'<g class="talk-part" style="--n:{i}"><g transform="translate({num(p["x"])} {num(-p["y"])}) rotate({num(-p["angle"])})">'
            place += f'<path d="{path([k["outline"], *k.get("holes", [])])}"/>'

            if k.get("marks"):
                place += f'<path class="talk-mark" d="{path(k["marks"], False)}"/>'

            place += "</g>"

            if size > widest * 0.012:
                place += f'<text x="{num(round(lx, 1))}" y="{num(round(-ly, 1))}" font-size="{num(round(size, 1))}">{esc(k["name"]) if short else p["part"]}</text>'

            body.append(place + "</g>")

        shared = layout.get("shared", {}).get(str(u["sheet"]))

        if shared:
            body.append(f'<path class="talk-shared" d="{path(shared, False)}"/>')

        label = f"Sheet {n + 1}, {num(w)} x {num(h)}"
        pad = widest * 0.004
        out.append(
            f'<figure class="talk-sheet" style="--w:{num(round(w / widest, 4))};--share:{num(round(w / total, 4))};--ratio:{num(round(w / h, 3))}"><figcaption><b>{label}</b> {num(u["used_percent"])} % used</figcaption>'
            f'<svg viewBox="{num(-pad)} {num(-h - pad)} {num(w + 2 * pad)} {num(h + 2 * pad)}" role="img" aria-label="{label}, {u["parts"]} parts, {num(u["used_percent"])} percent used">'
            f'<rect class="talk-ground" x="0" y="{num(-h)}" width="{num(w)}" height="{num(h)}"/>{"".join(body)}</svg></figure>'
        )

    legend = "; ".join(f"{i} {esc(k)}" for i, k in enumerate(names, 1)) if not short else ""

    return (
        f'<div class="talk-sheets" data-cols="{cols if len(use) > 1 else 0}" data-count="{len(layout["placed"])}">{"".join(out)}</div>'
        + (f'<p class="talk-legend">{legend}</p>' if legend else "")
    )


# ---- the talk ------------------------------------------------------------------------------------


def step(kind, who, body, attrs=""):
    return f'<li class="talk-step talk-{kind}"{attrs}><p class="talk-who">{who}</p>{body}</li>'


def files(names, folder="../assets/mcp/sessions/"):
    return "".join(
        f'<a class="talk-file" href="{folder}{esc(n)}" download>{esc(n)}</a>' for n in names
    )


def fragment(s):
    items = []
    beside = s.get("beside")  # show the talk in two columns, a new one after this many steps

    for i, x in enumerate(s["steps"]):
        if x["who"] == "you":
            items.append(step("you", "You", f"<p>{esc(x['text'])}</p>", " data-copy"))
        elif x["who"] == "assistant":
            body = md(x["text"])
            items.append(step("assistant", "Assistant", body))
        else:
            tool = f'<div class="talk-call"><p><code>{esc(x["tool"])}</code> <span>{esc(x["label"])}</span></p>{settings_table(x["settings"])}</div>'
            items.append(step("tool", "The assistant calls OpenNest", tool))
            body = f'<p class="talk-fact">{esc(x["answer"])}</p>'

            if x.get("table"):
                head, *rows = x["table"]
                body += (
                    '<div class="talk-table"><table class="talk-t"><thead><tr>'
                    + "".join(f"<th>{esc(c)}</th>" for c in head)
                    + "</tr></thead><tbody>"
                )
                body += (
                    "".join(
                        "<tr>" + "".join(f"<td>{esc(str(c))}</td>" for c in r) + "</tr>"
                        for r in rows
                    )
                    + "</tbody></table></div>"
                )

            if x.get("layout"):
                body += drawing(x["layout"], x["use"], x["names"], bool(beside))
            elif x["tool"] == "inspect_parts":
                body = (
                    body.replace(
                        '<div class="talk-table">',
                        '<div class="talk-look"><div class="talk-table">',
                    )
                    + f'<img src="../assets/mcp/sessions/{x["picture"]}" alt="{esc(x["alt"])}" width="{x["size"][0]}" height="{x["size"][1]}" loading="lazy"></div>'
                )

            if x.get("files"):
                body += f'<p class="talk-files">Written: {files(x["files"])}</p>'

            items.append(
                step("answer", f"OpenNest answers <span>after {esc(x['took'])}</span>", body)
            )

    inputs = f"Drawing: {files(s['inputs'])} " if s.get("inputs") else ""
    foot = f'<p class="talk-foot">{inputs}<span>{esc(s["note"])} <a href="../assets/mcp/sessions/{s["id"]}.json" download>Recording</a></span></p>'
    fold = s.get("fold")

    if fold:
        foot = (
            f'<div class="talk-fold"><p class="talk-who">{esc(fold["title"])}</p><ol class="talk-steps">{"".join(items[fold["from"] :])}</ol></div>'
            + foot
        )
        items = items[: fold["from"]]

    if beside:
        items = [
            x.replace("<li ", f'<li style="--col:{i // beside + 1};--row:{i % beside + 1}" ', 1)
            for i, x in enumerate(items)
        ]

    return f'<section class="talk" id="talk-{s["id"]}" data-talk aria-label="{esc(s["title"])}"><ol class="talk-steps{" talk-beside" if beside else ""}">{"".join(items)}</ol>{foot}</section>\n'


if __name__ == "__main__":
    for name in sorted(os.listdir(DATA)):
        if name.endswith(".json") and not name.startswith("film_"):
            with open(os.path.join(DATA, name), encoding="utf-8") as f:
                s = json.load(f)

            text = fragment(s) + (
                '<script src="../javascripts/mcp-replay.js" defer></script>\n'
                if s["id"] == FIRST
                else ""
            )

            with open(
                os.path.join(OUT, f"mcp_{s['id']}.html"), "w", encoding="utf-8", newline="\n"
            ) as f:
                f.write(text)

            print(f"mcp_{s['id']}.html, {len(text) // 1024} KB")
