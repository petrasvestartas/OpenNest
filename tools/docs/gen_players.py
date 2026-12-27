#!/usr/bin/env python3
"""Generates the interactive examples of the component pages.

    pip install rhino3dm shapely compas_nest==0.3.0 playwright
    python tools/docs/gen_players.py [name ...]           data and include fragments
    python tools/docs/gen_players.py --pictures [name ...]   also the static pictures (needs Google Chrome)

Input:   the .ghx files under docs/components/files (components, bounds, wires, values, geometry), the input tables of the
         pages (explanations), and tools/docs/players/examples.py (steps, sentences, values the reader can change).
Output:  docs/assets/players/<name>.json, <name>.webp and docs/_figures/player_<name>.html (include it with --8<--).
Layouts are results of the real solvers, checked with shapely before they are written: no overlap, inside the sheet, gap kept.
"""

import argparse
import hashlib
import html
import json
import math
import os
import re
import shutil
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path[:0] = [os.path.join(ROOT, "tools", "docs", "players"), os.path.join(ROOT, "tools", "docs")]
import align  # noqa: E402
import geo  # noqa: E402
import ghx  # noqa: E402

DOCS = os.path.join(ROOT, "docs")
OUT, FIG = os.path.join(DOCS, "assets", "players"), os.path.join(DOCS, "_figures")
# component name: page with its input table, icon
PAGES = {
    "OpenNest1": ("opennest1", "opennest"),
    "OpenNest2": ("opennest2", "opennest_2"),
    "OpenNestCollision": ("opennest_collision", "nest_collision"),
    "OpenNestConstructive": ("opennest_constructive", "nest_constructive"),
    "OpenNest3D": ("opennest3d", None),
    "NestOptions": ("nest_options", "nest_options"),
    "Geometry": ("geometry", "element"),
    "Geometry (Surfaces)": ("geometry_srf", "element_surface"),
    "Geometry (Rhino)": ("geometry_rhino", "element_rhino"),
    "Sheets": ("sheets", "sheet"),
    "Sheets (Surfaces)": ("sheets_surfaces", "sheet_surface"),
    "Merge": ("merge", "merge"),
    "Cut Lines": ("cut_lines", "cut_lines"),
    "Label": ("label", "label"),
    "Transform Object": ("transform_guid", "transform_element_rhino"),
    "Unroll": ("unroll", "unroll"),
    "Project": ("project", "project"),
    "Region Slits": ("region_slits", "region_slits"),
    "Rhino Objects": ("rhino_objects", None),
    "Text": ("text", "text"),
    "InscribeCircle": ("inscribe_circle", "inscribe_circle"),
    "Pack Objects": ("pack", "pack_objects"),
    "PCA": ("pca", "pca"),
    "PackingBoxes": ("bin_packing", "packing_boxes"),
    "BBoxEdges": ("bbox_edges", "bbox_edges"),
    "Simplify": ("simplify", "simplify"),
}
OPTION_ROWS = [
    ("num_of_rotations", "Rotations"),
    ("placement_type", "Packing"),
    ("seed", "Seed"),
    ("mutation", "Mutation"),
    ("population", "Population"),
    ("all_rotations", "All Rotations"),
    ("element_holes", "Element Holes"),
    ("batch", "Batch"),
    ("font", "Sheet Font"),
    ("input_order", "Input Order"),
    ("any_sheet_order", "Any Sheet Order"),
    ("fewer_sheets", "Fewer Sheets"),
]
OPTION_NAMES = {
    "placement_type": ["Box", "Gravity", "Squeeze", "Bottom Left"],
    "all_rotations": ["Off", "On"],
    "element_holes": ["Off", "Fill"],
    "batch": ["Off", "On"],
    "input_order": ["Off", "On"],
    "any_sheet_order": ["Off", "On"],
    "fewer_sheets": ["Off", "On"],
}


# ---- text of the pages ---------------------------------------------------------------------------
def to_html(md, page):
    """The little Markdown that the tables use. Links are written for a page that lies beside `page`."""

    def link(m):
        url = m.group(2)

        if url.startswith("#"):
            url = f"../{page}/{url}"
        elif not url.startswith("http"):
            url = re.sub(r"^([\w/.]+?)\.md", r"\1/", url)
            url = "../" + url

        return f'<a href="{url}">{m.group(1)}</a>'

    s = re.sub(r"\[([^\]]+)\]\(([^)]+)\)", link, md)
    s = re.sub(r"`([^`]+)`", r"<code>\1</code>", s)
    s = re.sub(r"\*\*([^*]+)\*\*", r"<b>\1</b>", s)

    return re.sub(r"(?<!\w)_([^_]+)_(?!\w)", r"<i>\1</i>", s)


def page_help(name):
    page, icon = PAGES[name]
    text = open(os.path.join(DOCS, "components", page + ".md"), encoding="utf-8").read()
    out = {
        "u": f"../{page}/",
        "d": to_html(text.split("\n\n")[1].replace("\n", " "), page),
        "ic": icon,
        "in": {},
        "out": {},
        "opt": {},
    }

    if icon and not os.path.exists(os.path.join(OUT, "icons", icon + ".svg")):
        os.makedirs(os.path.join(OUT, "icons"), exist_ok=True)
        shutil.copy(
            os.path.join(DOCS, "assets", "icons", icon + ".svg"),
            os.path.join(OUT, "icons", icon + ".svg"),
        )

    for title, body in re.findall(r"^## (.+?)\n(.*?)(?=^## |\Z)", text, re.S | re.M):
        key = (
            "in"
            if title.startswith("Input")
            else "out"
            if title.startswith("Output")
            else "opt"
            if title.startswith("Option")
            else None
        )

        if not key:
            continue

        for row in re.findall(r"^\| \*\*(.+?)\*\*(.*)$", body, re.M):
            cells = [c.strip() for c in re.split(r"(?<!\\)\|", row[1])]
            out[key].setdefault(row[0], [cells[1], to_html(cells[-2], page)])

    return out


# ---- the graph -----------------------------------------------------------------------------------
def options_of(n):
    if n.name != "OpenNest2" and n.name != "OpenNest1" and not n.options:
        return None

    rows = []

    for key, name in OPTION_ROWS:
        if key in n.options:
            v = n.options[key]
            rows.append({"l": name, "v": OPTION_NAMES[key][int(v)] if key in OPTION_NAMES else v})

    return rows if n.expanded else []


def graph(ex, nodes, wires):
    out, wired = [], {w[2] for w in wires}

    def target(i):  # like Grasshopper, a slider without a name shows the name of the input it feeds
        w = next(w for w in wires if w[0] == i)
        return ghx.item(nodes[w[2]].ins[w[3]], "NickName") if nodes[w[2]].ins else "Slider"

    for n in nodes:
        if n.kind in ("group", "note") or n.i in ex.skip:
            continue

        d = {
            "id": n.i,
            "k": n.kind,
            "nm": n.name,
            "nk": n.nick
            if n.nick != n.name or n.kind in ("comp", "param")
            else (n.name if n.kind in ("toggle", "button") else ""),
            "d": n.desc.split("\n")[0],
            "b": [round(v, 1) for v in n.bounds],
        }

        if n.hidden:
            d["hid"] = 1

        if n.kind == "param" and n.i in wired:
            d["wired"] = 1

        if n.kind == "slider":
            v = round(n.slider["Value"], n.slider["Digits"] if n.slider["Interval"] != 1 else 0)
            d |= {
                "lo": n.slider["Min"],
                "hi": n.slider["Max"],
                "v": int(v) if v == int(v) else v,
                "nk": n.nick or target(n.i),
            }

        if n.kind == "panel":
            d["v"] = ex.panels.get(n.i, n.text or "")

        if n.kind == "toggle":
            d["v"], d["nk"] = "True" if n.toggle == "true" else "False", n.nick or "Toggle"

        if n.kind == "comp":
            d["bar"] = round(n.pivot[0], 1)

            for key, ports in (("in", n.ins), ("out", n.outs)):
                d[key] = []

                for k, p in enumerate(ports):
                    b = ghx.rect(p)[0]
                    row = {
                        "n": ghx.item(p, "NickName") or ghx.item(p, "Name"),
                        "y": round(b[1] + b[3] / 2, 1),
                        "h": round(b[3], 1),
                        "d": ghx.item(p, "Description", "").split("\n")[0],
                    }

                    if row["n"] == "Input Order":  # files of older versions keep the old words
                        row["d"] = (
                            "0 Off: the solver chooses the order. 1 Loose: your order, gaps on earlier sheets may be filled. 2 Strict: no part goes back."
                        )

                    if key == "in" and not any(w[2] == n.i and w[3] == k for w in wires):
                        v = [x for _, x in n.data(k) if isinstance(x, str)]

                        if v:
                            row["v"] = ", ".join(v[:4])

                    d[key].append(row)

            rows = (
                options_of(n)
                if n.name in ("OpenNest2", "OpenNestCollision", "OpenNestConstructive")
                else None
            )

            if rows is not None:
                d["opt"] = rows
                d["low"] = max(b[1] + b[3] for b in (ghx.rect(p)[0] for p in n.ins + n.outs)) + 1

            if n.i in ex.messages:
                d["msg"] = ex.messages[n.i]

        out.append(d)

    groups, by_guid = [], {n.guid: n for n in nodes}

    def members(g):
        return [
            m
            for i in g.members
            if i in by_guid
            for m in ([by_guid[i]] if by_guid[i].kind != "group" else members(by_guid[i]))
        ]

    for g in nodes:
        m = (
            [x for x in members(g) if x.kind not in ("group", "note") and x.i not in ex.skip]
            if g.kind == "group"
            else []
        )

        if len(m) > 1:
            x0, y0 = min(x.bounds[0] for x in m) - 12, min(x.bounds[1] for x in m) - 10
            x1, y1 = (
                max(x.bounds[0] + x.bounds[2] for x in m) + 12,
                max(x.bounds[1] + x.bounds[3] for x in m) + 14,
            )
            groups.append(
                {
                    "b": [round(v, 1) for v in (x0, y0, x1 - x0, y1 - y0)],
                    "t": "" if len(g.nick) > 90 or g.nick == "sheets" else g.nick,
                    "m": [x.i for x in m],
                }
            )

    return out, sorted(groups, key=lambda g: -g["b"][2] * g["b"][3])


# ---- an example ----------------------------------------------------------------------------------
class Example:
    """Built by a function in examples.py. Coordinates are model units until write()."""

    def __init__(self, name, file, title, foot=None, whole=None):
        self.name, self.file, self.title = name, file, title
        self.nodes, self.wires = ghx.read(os.path.join(DOCS, "components", "files", file))
        self.skip, self.panels, self.messages, self.why, self.about = set(), {}, {}, {}, {}
        self.steps, self.shapes, self.inputs, self.solves, self.extra = (
            [],
            [],
            [],
            [],
            {"whole": whole} if whole else {},
        )
        self.foot = (
            foot
            or "Stored results of the real solver. Your Rhino may show a slightly different one."
        )

    def step(self, add, say, main=None, run=None):
        add = add if isinstance(add, (list, tuple)) else [add]
        self.steps.append(
            {
                "add": add,
                "say": to_html(say, "x"),
                "main": main if main is not None else add[-1] if add else None,
                "run": run,
            }
        )

    def shape(self, rings, marks=None, text=None):
        """A closed shape [outline, hole, ...] where it was drawn. Returns its number."""
        self.shapes.append((rings, marks, text))

        return len(self.shapes) - 1

    def show(self, node, rings_list, role="line"):
        self.inputs.append({"n": node, "s": [self.shape(r) for r in rings_list], "role": role})
        return self.inputs[-1]["s"]

    def curves(self, node, port=None):
        """Rings of the curves stored in a component of the file."""
        return [
            geo.ring(g)
            for _, g in self.nodes[node].data(port)
            if g is not None and not isinstance(g, (str, tuple))
        ]

    def solve(self, node, controls, fn, run=None, sheets=None, uses=(), name=None):
        """fn(values) -> layout for every combination of the values of the controls."""
        layouts, combos = {}, [[]]

        for c in controls:
            combos = [a + [i] for a in combos for i in range(len(c["v"]))]

        for combo in combos:
            layouts["-".join(map(str, combo)) or "x"] = fn(
                {c["id"]: c["v"][i] for c, i in zip(controls, combo)}
            )

        self.solves.append(
            {
                "node": node,
                "run": run,
                "sheets": sheets,
                "uses": list(uses),
                "controls": controls,
                "layouts": layouts,
                "name": name,
            }
        )

    def data(self):
        """What the player gets: whole numbers in units of q, the graph and the explanations."""
        shown = [n for n in self.nodes if n.kind not in ("group", "note") and n.i not in self.skip]
        placed = [i for s in self.steps for i in s["add"]]
        assert sorted(placed) == sorted(n.i for n in shown), (
            f"{self.name}: components of the file and of the steps differ: {sorted(set(placed) ^ {n.i for n in shown})}"
        )
        seen, order = set(), {}

        for k, s in enumerate(self.steps):
            seen |= set(s["add"])
            s["w"] = [
                i
                for i, w in enumerate(self.wires)
                if i not in order and w[0] in seen and w[2] in seen
            ]
            order |= {i: k for i in s["w"]}

        assert len(order) == len(self.wires), f"{self.name}: wires without a step"

        for s in self.solves:  # what the sheets are made from: its drawing gives way to the sheets
            up = {s["sheets"]} if s["sheets"] is not None else set()

            for _ in self.wires:
                up |= {w[0] for w in self.wires if w[2] in up}

            s["from"] = sorted(up & {d["n"] for d in self.inputs})

        for k, s in enumerate(
            self.solves
        ):  # without a toggle the result is there as soon as everything is connected
            if not any(k in (t["run"] or []) for t in self.steps):
                s["auto"] = max(
                    [order[i] for i, w in enumerate(self.wires) if w[2] == s["node"]]
                    + [i for i, t in enumerate(self.steps) if s["node"] in t["add"]]
                )

        pts = [p for r, _, _ in self.shapes for q in r for p in q] or [
            p
            for s in self.solves
            for a in s["layouts"].values()
            for d in a.get("draw", [])
            for r in d.get("r", [])
            for p in r
        ]
        size = max(
            max(p[0] for p in pts) - min(p[0] for p in pts),
            max(p[1] for p in pts) - min(p[1] for p in pts),
        )
        q = 10 ** math.floor(math.log10(size / 20000))
        q = next(m * q for m in (5, 2, 1) if m * q <= size / 20000)

        def u(v):
            return round(v / q)

        def flat(ring, cx=0, cy=0):
            a = [(u(x) - cx, u(y) - cy) for x, y in ring]
            a = [p for i, p in enumerate(a) if i == 0 or p != a[i - 1]]

            return [
                *a[0],
                *(
                    v
                    for i in range(1, len(a))
                    for v in (a[i][0] - a[i - 1][0], a[i][1] - a[i - 1][1])
                ),
            ]

        shapes, centre = [], []

        for rings, marks, text in self.shapes:
            xs, ys = [p[0] for p in rings[0]], [p[1] for p in rings[0]]
            c = (u((min(xs) + max(xs)) / 2), u((min(ys) + max(ys)) / 2))
            centre.append(c)
            s = {
                "r": [flat(r, *c) for r in rings],
                "c": c,
                "w": u(max(xs) - min(xs)),
                "h": u(max(ys) - min(ys)),
            }

            if marks:
                s["m"] = [flat(m, *c) for m in marks]

            if text:
                s["t"] = [text[0], u(text[1])]

            shapes.append(s)

        def layout(a):
            p = []

            for s, x, y, ang, sheet in a.get("p", []):
                cx, cy = centre[s][0] * q, centre[s][1] * q
                p += [
                    s,
                    u(cx * math.cos(ang) - cy * math.sin(ang) + x),
                    u(cx * math.sin(ang) + cy * math.cos(ang) + y),
                    round(math.remainder(ang, 2 * math.pi) * 1e5),
                    sheet,
                ]

            out = {
                "sh": [
                    [s, centre[s][0] + u(x), centre[s][1] + u(y)] for s, x, y in a.get("sh", [])
                ],
                "p": p,
            }

            for key in ("info", "msg", "panels"):
                if a.get(key):
                    out[key] = a[key]

            if a.get("draw"):
                out["draw"] = [
                    (
                        {
                            "t": d["t"],
                            "x": u(d["at"][0]),
                            "y": u(d["at"][1]),
                            "z": u(d["size"]),
                            "c": d["c"],
                        }
                        if "t" in d
                        else {"o": [u(v) for v in d["o"]], "c": d["c"]}
                        if "o" in d
                        else {"r": [flat(r) for r in d["r"]], "c": d["c"]}
                        | ({"z": 1} if d.get("z") else {})
                    )
                    for d in a["draw"]
                ]

            if a.get("laser"):
                out["laser"] = {k: [flat(r) for r in v] for k, v in a["laser"].items()}

            if (
                a.get("draw")
                and any("t" not in d for d in a["draw"])
                and not a.get("p")
                and not a.get("sh")
                or a.get("box")
            ):
                pts = (
                    [p for d in a.get("draw", []) for r in d.get("r", []) for p in r]
                    + [
                        (d["o"][0] + s * d["o"][2], d["o"][1] + s * d["o"][2])
                        for d in a.get("draw", [])
                        if "o" in d
                        for s in (-1, 1)
                    ]
                    + list(a.get("box") or [])
                )
                out["box"] = [
                    u(min(p[0] for p in pts)),
                    u(min(p[1] for p in pts)),
                    u(max(p[0] for p in pts)),
                    u(max(p[1] for p in pts)),
                ]

            return out

        nodes, groups = graph(self, self.nodes, self.wires)
        assert not groups, f"{self.name}: align.py does not move groups"
        align.align(nodes, self.wires)
        names = {n.name for n in shown if n.name in PAGES}
        data = {
            "id": self.name,
            "title": self.title,
            "file": self.file,
            "q": q,
            "foot": self.foot,
            "nodes": nodes,
            "wires": self.wires,
            "groups": groups,
            "help": {n: page_help(n) for n in sorted(names)},
            "why": self.why,
            "about": self.about,
            "steps": [{k: v for k, v in s.items() if v is not None} for s in self.steps],
            "shapes": shapes,
            "inputs": self.inputs,
            "solves": [
                s
                | {"layouts": {k: layout(v) for k, v in s["layouts"].items()}}
                | (
                    {"live": s["live"] | {"sheets": layout({"sh": s["live"]["sheets"]})["sh"]}}
                    if s.get("live")
                    else {}
                )
                for s in self.solves
            ],
        } | self.extra
        import rhino

        kinds = rhino.kinds(self)

        if kinds:
            data["wires"] = [[*w, k] for w, k in zip(self.wires, kinds)]

        photos = os.path.join(OUT, self.name + "_gh1.json")  # tools/docs/players/photos.py

        if os.path.exists(photos):
            data["photo"] = json.load(open(photos, encoding="utf-8"))

        return {k: v for k, v in data.items() if v not in ({}, None)}

    def write(self):
        data = self.data()
        two = os.path.join(OUT, self.name + "_gh2.json")  # tools/docs/players/gh2.py

        if os.path.exists(two):
            data["gh2"] = (
                f"{self.name}_gh2.json?{hashlib.sha1(open(two, 'rb').read()).hexdigest()[:8]}"
            )

        nodes = data["nodes"]
        text = json.dumps(data, separators=(",", ":"), ensure_ascii=False)
        os.makedirs(OUT, exist_ok=True)
        open(os.path.join(OUT, self.name + ".json"), "w", encoding="utf-8").write(text)
        mark = hashlib.sha1(text.encode()).hexdigest()[:8]
        # Links in this fragment are seen from docs/components/<page>/
        open(os.path.join(FIG, f"player_{self.name}.html"), "w", encoding="utf-8").write(
            f'<div class="gh-player" data-player="{self.name}.json?{mark}" style="min-height:52rem">\n<noscript><img src="../../assets/players/{self.name}.webp" alt="{html.escape(self.title)}: the finished definition in Grasshopper and its result" loading="lazy"></noscript>\n</div>\n'
        )
        print(
            f"{self.name}: {len(nodes)} components, {len(self.wires)} wires, {len(self.steps)} steps, {sum(len(s['layouts']) for s in self.solves)} layouts, {len(text) / 1024:.0f} KB",
            flush=True,
        )


def pictures(names):
    """Static picture of the finished player, for readers without JavaScript."""
    import functools
    import http.server
    import io
    import threading

    from PIL import Image
    from playwright.sync_api import sync_playwright

    server = http.server.ThreadingHTTPServer(
        ("127.0.0.1", 0),
        functools.partial(
            type(
                "Quiet", (http.server.SimpleHTTPRequestHandler,), {"log_message": lambda *a: None}
            ),
            directory=DOCS,
        ),
    )
    threading.Thread(target=server.serve_forever, daemon=True).start()
    page_text = (
        '<!doctype html><meta charset="utf-8"><link rel="stylesheet" href="/stylesheets/player.css"><body class="md-typeset" style="margin:0;font-family:Inter,sans-serif;--md-default-bg-color:#fff;--md-default-fg-color:#1d1d1d;--md-default-fg-color--light:#646464;'
        '--md-default-fg-color--lightest:#dcdcdc"><div style="width:760px"><div class="gh-player" data-player="%s.json" style="margin:0"></div></div><script src="/javascripts/player_loader.js"></script>'
    )

    with sync_playwright() as p:
        browser = p.chromium.launch(channel="chrome")
        page = browser.new_page(
            viewport={"width": 800, "height": 1200},
            device_scale_factor=1.6,
            reduced_motion="reduce",
        )

        for name in names:
            page.route(
                "**/player.html",
                lambda route, _=None, n=name: route.fulfill(
                    body=(
                        page_text.replace(
                            'class="gh-player" data-player=',
                            'class="gh-player gh-order" data-order=',
                        )
                        if n == "fixed_order_page"
                        else page_text
                    )
                    % n,
                    content_type="text/html",
                ),
            )
            page.goto(f"http://127.0.0.1:{server.server_port}/player.html")
            page.wait_for_selector(".gh-player[data-on=yes]")

            if name == "fixed_order_page":
                page.evaluate(
                    "() => { const p = document.querySelector('.gh-player').player; p.show(p.n); }"
                )
            else:
                page.evaluate(
                    """async () => { const p = document.querySelector('.gh-player').player; await new Promise(r => setTimeout(r, 400)); document.querySelectorAll('.ghp-zoom').forEach(e => e.style.display = 'none'); }"""
                )

            shot = page.locator(
                ".gho-stage" if name == "fixed_order_page" else ".ghp-stage"
            ).screenshot(type="png")
            Image.open(io.BytesIO(shot)).convert("RGB").save(
                os.path.join(OUT, name + ".webp"), quality=82, method=6
            )
            page.unroute("**/player.html")

        browser.close()

    server.shutdown()


if __name__ == "__main__":
    import examples_rhino  # noqa: F401
    import rhino

    import examples

    parser = argparse.ArgumentParser()
    parser.add_argument("names", nargs="*")
    parser.add_argument(
        "--libs",
        default=os.path.join(ROOT, "scratch", "libs"),
        help="folder with the built nfp_nest and nest_spectral libraries",
    )
    parser.add_argument(
        "--rhino",
        default=os.path.join(ROOT, "scratch", "rhino", "dump"),
        help="folder with the results from Rhino",
    )
    parser.add_argument("--pictures", action="store_true")
    parser.add_argument("--only-pictures", action="store_true")
    args = parser.parse_args()
    examples.LIBS, rhino.DUMP = args.libs, args.rhino
    todo = args.names or [*examples.ALL, "fixed_order_page"]

    if not args.only_pictures:
        for n in todo:
            if n == "fixed_order_page":
                import order_page

                order_page.make(OUT, FIG, args.libs)
            else:
                examples.ALL[n]().write()

    if args.pictures or args.only_pictures:
        pictures(todo)
