"""The definitions of the players in Grasshopper 2.

gh2.py <photos> <results> [name ...]
    reads the photos and positions that Rhino made of the .ghz files (<photos>/<name>.json and pictures) and the results of the same
    files (<results>/<name>_<combination>.json) and writes docs/assets/players/<name>_gh2.json and .webp: what differs from
    Grasshopper 1. The objects have the numbers of the Grasshopper 1 file, so steps and values stay the same. Layouts are stored only
    where Grasshopper 2 gives another one. Run gen_players.py before and after it.
"""

import hashlib
import json
import os
import sys
import tempfile

from PIL import Image

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
sys.path.insert(0, os.path.join(ROOT, "tools", "docs"))
import align  # noqa: E402
import examples_rhino  # noqa: E402, F401
import ghx  # noqa: E402
import rhino  # noqa: E402
import rhino_jobs  # noqa: E402
from shapely.geometry import Polygon  # noqa: E402
from shapely.ops import polylabel  # noqa: E402

import examples  # noqa: E402

OUT, FILES = (
    os.path.join(ROOT, "docs", "assets", "players"),
    os.path.join(ROOT, "docs", "components", "files"),
)
Z = 2.5  # pixels per unit of the canvas
NAMES = {"Outlines": "Parts"}  # ports with another name in Grasshopper 2
OUTPUTS = {"All Geo": "All Geometry"}
# whole example where it is not the file of the same name without small_
MORE = {
    "opennest1": "opennest1/opennest1.ghz",
    "opennest2": "opennest2/opennest2.ghz",
    "opennest_collision": "opennest_collision/opennest_collision.ghz",
    "opennest_constructive": "opennest_constructive/opennestconstructive.ghz",
    "cut_lines": "cut_lines/cut_lines.ghz",
}


def pair(one, two):
    """For every port of Grasshopper 1 the place of the same port in Grasshopper 2: by name, the others by place."""
    found = [
        next(
            (k for k, b in enumerate(two) if b == a or b == NAMES.get(a) or b == OUTPUTS.get(a)),
            None,
        )
        for a in one
    ]

    if len(set(found) - {None}) < len([f for f in found if f is not None]):  # the same name twice
        found = [None] * len(one)

    free = [k for k in range(len(two)) if k not in found]

    if None in found and len(one) == len(two):
        found = [f if f is not None else k if k in free else free[0] for k, f in enumerate(found)]

    return found


def sprite(name, tiles):
    """All photos in one picture: {node: {state: [x, y, width, height, dx, dy]}}"""
    tiles.sort(key=lambda t: -t[0].height)
    wide, x, y, row, places = max(1200, max(t[0].width for t in tiles)), 0, 0, 0, {}
    spots = []

    for t in tiles:
        if x + t[0].width > wide:
            x, y, row = 0, y + row + 2, 0

        spots.append((x, y))
        x, row = x + t[0].width + 2, max(row, t[0].height)

    sheet = Image.new("RGBA", (wide, y + row))

    for (im, node, key, dx, dy), at in zip(tiles, spots):
        sheet.paste(im, at)
        places.setdefault(node, {})[key] = [*at, *im.size, round(dx, 2), round(dy, 2)]

    path = os.path.join(OUT, name + "_gh2.webp")
    sheet.save(path, lossless=True, quality=100, method=6)

    return {
        "f": f"{name}_gh2.webp?{hashlib.sha1(open(path, 'rb').read()).hexdigest()[:8]}",
        "z": Z,
        "s": list(sheet.size),
        "n": places,
    }


def knob(im):
    """Middle of the red knob of a slider, in pixels."""
    red = [
        x
        for x in range(im.width)
        for y in (im.height // 2 - 9, im.height // 2 + 9)
        if im.getpixel((x, y))[0] > 180 and im.getpixel((x, y))[1] < 80
    ]

    return (min(red) + max(red) + 1) / 2


def split(out):
    """Borders and All Geometry of Grasshopper 2 are flat lists: outline, its holes, next outline. One branch per part, like Grasshopper 1."""
    borders, whole = ([i for b in out[k] for i in b["items"]] for k in (1, 2))

    if any(map(rhino.is_line, whole)):  # marks between the outline and its holes
        rings, lines = [], {}

        for o in whole:
            if rhino.is_line(o):
                lines.setdefault(len(rings) - 1, []).append(o)
            else:
                rings.append(o)

        assert len(rings) == len(borders), "every outline and hole is there once"
        out[2] = [{"path": "{0}", "items": rings}]
        split(out)
        at = 0

        for a, b in zip(out[1], out[2]):
            n = len(a["items"])
            b["items"] += [o for i in range(at, at + n) for o in lines.get(i, [])]
            at += n

        return

    if len(whole) > len(borders):  # as many objects on every part, no holes
        n, rest = divmod(len(whole), len(borders))
        assert not rest and len(borders) == sum(len(b["items"]) for b in out[3]), (
            "every part has the same number of objects"
        )
        out[1] = [{"path": f"{{{i};0}}", "items": [a]} for i, a in enumerate(borders)]
        out[2] = [
            {"path": f"{{{i}}}", "items": whole[i * n : i * n + n]} for i in range(len(borders))
        ]
        out[6] = []

        return

    assert len(borders) == len(whole), "every part has its outlines only"
    groups = []

    for a, b in zip(borders, whole):
        p, q = (
            Polygon(rhino.xy(groups[-1][0][0]), [rhino.xy(h) for h, _ in groups[-1][1:]])
            if groups
            else None,
            Polygon(rhino.xy(a)),
        )  # a part in a hole is a part

        if (
            groups and p.contains(q.representative_point()) and q.area < 0.99 * p.area
        ):  # parts without a place lie on each other
            groups[-1].append((a, b))
        else:
            groups.append([(a, b)])

    out[1] = [{"path": f"{{{i};0}}", "items": [a for a, _ in g]} for i, g in enumerate(groups)]
    out[2] = [{"path": f"{{{i}}}", "items": [b for _, b in g]} for i, g in enumerate(groups)]
    out[6] = []


def results(name, ids, folder, one):
    """Layouts of Grasshopper 2 with their shapes, made by the same functions as those of Grasshopper 1."""
    nodes, _ = ghx.read(os.path.join(FILES, rhino_jobs.JOBS[name][0]))

    with tempfile.TemporaryDirectory() as tmp:
        for key, _ in rhino_jobs.combos(name):
            path, out = os.path.join(folder, f"{name}_{key}.json"), {}

            if not os.path.exists(path):
                return None

            two = json.load(open(path, encoding="utf-8"))

            for n, i in ids.items():
                o = {"name": nodes[n].name, "msg": "", "notes": []}

                for key2, ports in (("in", nodes[n].ins), ("out", nodes[n].outs)):
                    have = two[i].get(key2, [])
                    at = (
                        pair([ghx.item(p, "Name") for p in ports], [p["name"] for p in have])
                        if ports
                        else [0]
                    )
                    o[key2] = [
                        [{"path": b["path"], "items": b["items"]} for b in have[k]["data"]]
                        if k is not None and k < len(have)
                        else []
                        for k in at
                    ]

                if (
                    nodes[n].name == "Geometry (Rhino)"
                    and o["out"][1]
                    and not any(rhino.is_line(i) for b in o["out"][4] for i in b["items"])
                ):  # one branch per part, like Grasshopper 1
                    lines, whole = ([i for b in o["out"][k] for i in b["items"]] for k in (1, 4))
                    m = len(whole) // len(lines)
                    assert len(whole) == m * len(lines), "every part has the same number of objects"
                    o["out"][1] = [{"path": f"{{{k}}}", "items": [i]} for k, i in enumerate(lines)]
                    o["out"][4] = [
                        {"path": f"{{{k}}}", "items": whole[k * m : k * m + m]}
                        for k in range(len(lines))
                    ]

                if nodes[n].name.startswith("OpenNest") and nodes[n].name != "OpenNest1":
                    split(o["out"])

                if nodes[n].name == "OpenNest1":
                    o["out"][1] = [
                        {"path": f"{{{k}}}", "items": [g]}
                        for k, g in enumerate(g for b in o["out"][1] for g in b["items"])
                    ]

                out[nodes[n].guid] = o

            json.dump(out, open(os.path.join(tmp, f"{name}_{key}.json"), "w", encoding="utf-8"))

        rhino.DUMP = tmp
        data = examples.ALL[name]().data()

    for s in data["solves"]:  # Grasshopper 2 shows no message below a component
        for a in s["layouts"].values():
            a.pop("msg", None)
            a["sh"] = a["sh"][
                : max(a["p"][4::5], default=0) + 1
            ]  # and gives out the empty sheets too: only the used ones are shown

    own = {k: data[k] for k in ("q", "shapes", "inputs", "solves") if k in data}

    if (
        name == "order_of_parts"
    ):  # no holes, so no numbers in the file: they are written on the parts
        for a in own["solves"][0]["layouts"].values():
            for i, k in enumerate(a["p"][::5]):
                s = own["shapes"][k]
                assert s.get("t", [str(i + 1)])[0] == str(i + 1), (name, i, k)
                x, y, points = 0, 0, []

                for dx, dy in zip(s["r"][0][::2], s["r"][0][1::2]):
                    x, y = x + dx, y + dy
                    points.append((x, y))

                p = Polygon(points)
                at = polylabel(p, 1)
                s["t"] = [
                    str(i + 1),
                    round(min(p.exterior.distance(at) * 1.15, max(s["w"], s["h"]) * 0.3)),
                    round(at.x),
                    round(at.y),
                ]

    mine = [{k: [v["sh"], v["p"]] for k, v in s["layouts"].items()} for s in one["solves"]]
    own["foot"] = {
        "order_of_parts": "Stored results of the real solver. OpenNest1 in Grasshopper 2 takes outlines without holes; the numbers only show the order.",
        "opennest1": "Stored results of the real solver. OpenNest1 in Grasshopper 2 takes outlines without holes.",
    }.get(name, one["foot"])

    return (
        None
        if [{k: [v["sh"], v["p"]] for k, v in s["layouts"].items()} for s in own["solves"]] == mine
        else own
    )


def bridge(one, have):
    """Leaves out the wires of objects that are missing in Grasshopper 2; what went through such an object goes straight on. New steps, if any."""
    wires, steps = one["wires"], one["steps"]

    if all(w[0] in have and w[2] in have for w in wires):
        return None

    keep, new = {}, []

    for k, w in enumerate(wires):
        if w[2] not in have:
            continue

        if w[0] not in have:
            before = next((v for v in wires if v[2] == w[0]), None)

            if before is None:
                continue

            w = [*before[:2], w[2], w[3], w[4]]

        keep[k] = len(new)
        new.append(w)

    one["wires"] = new
    steps = [
        s | {"add": [n for n in s["add"] if n in have], "w": [keep[w] for w in s["w"] if w in keep]}
        for s in steps
    ]
    assert all(s["add"] or s["w"] or s.get("run") for s in steps), "a step without anything to do"

    return steps


def make(name, folder, dumps):
    one = json.load(open(os.path.join(OUT, name + ".json"), encoding="utf-8"))
    jobs = json.load(open(os.path.join(folder, name + "_spec.json")))
    info = json.load(open(os.path.join(folder, name + ".json")))
    nodes, tiles, spots, by = [], [], {}, {j["id"]: j for j in jobs["objects"]}
    one["nodes"] = [
        n for n in one["nodes"] if str(n["id"]) in by
    ]  # some objects are not needed in Grasshopper 2

    for n in one["nodes"]:
        job = by[str(n["id"])]
        a, m = (
            info[job["guid"]],
            {k: n[k] for k in ("id", "k", "nm", "nk", "d", "v", "lo", "hi", "wired") if k in n},
        )
        x, y, w, h = a["pin"]["bounds"]
        m["b"] = [round(v, 1) for v in (x, y, w, h)]

        if n["k"] != "comp":
            m["py"] = a["pin"]["outlet"][1]

        if n["k"] == "comp":
            m["bar"] = round(x + w / 2, 1)

            for key in ("in", "out"):
                at = pair([p["n"] for p in n[key]], [p["name"] for p in a[key]])
                spots[n["id"], key] = at
                m[key] = []

                for k, p in enumerate(a[key]):
                    b, (_gx, gy) = (
                        p["pin"]["bounds"],
                        p["pin"]["inlet" if key == "in" else "outlet"],
                    )
                    q = n[key][at.index(k)] if k in at else {}
                    gy -= 3000 * round(
                        (b[1] - y) / 3000
                    )  # the photos were taken with the objects 3000 apart
                    m[key].append(
                        {
                            "n": p["name"],
                            "y": round(gy, 1),
                            "h": round(b[3], 1),
                            "d": q.get("d") or p.get("info") or "",
                        }
                        | ({"v": q["v"]} if "v" in q else {})
                        | ({"h2": q["n"]} if q and q["n"] != p["name"] else {})
                    )

        marks = []

        for i, s in enumerate(job["states"]):
            key = f"{name}_{job['id']}_{i}"
            im = Image.open(os.path.join(folder, key + ".png")).convert("RGBA")
            dx, dy = info["photos"][key]["at"]
            x0, y0, x1, y1 = im.getchannel("A").point(lambda v: 255 if v > 3 else 0).getbbox()

            if s["kind"] == "slider":
                marks.append((s["value"], x + dx + knob(im) / Z))

            tiles.append((im.crop((x0, y0, x1, y1)), job["id"], s["key"], dx + x0 / Z, dy + y0 / Z))

        if n["k"] == "slider":
            m["track"] = [round(x + w * 0.25, 1), round(x + w - 20, 1)]

        if len(marks) > 1:  # places of the lowest and the highest value on the rail
            (v0, x0), (v1, x1) = marks[0], marks[-1]
            m["track"] = [
                round(x0 + (v - v0) * (x1 - x0) / (v1 - v0), 1) for v in (n["lo"], n["hi"])
            ]

        if n["k"] == "panel":  # one photo per result; the text of the layout is its name
            for key, _ in rhino_jobs.combos(name):
                base = os.path.join(folder, f"{name}_panels_{key}")

                if os.path.exists(base + ".json"):
                    dx, dy = json.load(open(base + ".json"))["photos"][
                        f"{name}_panels_{key}_{n['id']}_0"
                    ]["at"]
                    im = Image.open(f"{base}_{n['id']}_0.png").convert("RGBA")
                    x0, y0, x1, y1 = (
                        im.getchannel("A").point(lambda v: 255 if v > 3 else 0).getbbox()
                    )
                    text = "\n".join(
                        str(i)
                        for b in json.load(
                            open(os.path.join(dumps, f"{name}_{key}.json"), encoding="utf-8")
                        )[job["guid"]]["out"][0]["data"]
                        for i in b["items"]
                    )
                    tiles.append(
                        (im.crop((x0, y0, x1, y1)), job["id"], text, dx + x0 / Z, dy + y0 / Z)
                    )

        nodes.append(m)

    place = {n["id"]: n for n in nodes}
    steps = bridge(one, set(place))

    def port(node, key, k):
        return spots[node, key][k] if (node, key) in spots else 0

    # the list outputs of a component are lists here, not trees; what a free parameter holds is the
    # same in both
    two = json.load(
        open(
            os.path.join(dumps, f"{name}_{next(rhino_jobs.combos(name))[0]}.json"), encoding="utf-8"
        )
    )
    ids = {n["id"]: by[str(n["id"])]["guid"] for n in one["nodes"]}

    def kind(a, k, was):
        return (
            was
            if place[a]["k"] != "comp"
            else int(sum(len(b["items"]) for b in two[ids[a]]["out"][k]["data"]) > 1)
        )

    wires = [
        [a, port(a, "out", ao), b, port(b, "in", bi), kind(a, port(a, "out", ao), k)]
        for a, ao, b, bi, k in one["wires"]
    ]
    align.align(nodes, wires)
    file = os.path.join("examples_gh2", rhino_jobs.JOBS[name][0][:-4] + ".ghz")
    assert os.path.exists(os.path.join(FILES, file)), file
    big = os.path.join(
        "examples_gh2",
        MORE.get(name, rhino_jobs.JOBS[name][0].replace("small_", "", 1)[:-4] + ".ghz"),
    )
    out = {
        "gh": 2,
        "file": file,
        "nodes": nodes,
        "wires": wires,
        "photo": sprite(name, tiles),
        "whole": big if big != file and os.path.exists(os.path.join(FILES, big)) else None,
    }

    return out | ({"steps": steps} if steps else {}) | (results(name, ids, dumps, one) or {})


if __name__ == "__main__":
    examples.LIBS = os.path.join(ROOT, "scratch", "libs")

    for name in sys.argv[3:] or [
        f[:-10] for f in sorted(os.listdir(sys.argv[1])) if f.endswith("_spec.json")
    ]:
        data = make(name, sys.argv[1], sys.argv[2])
        text = json.dumps(data, separators=(",", ":"), ensure_ascii=False)
        open(os.path.join(OUT, name + "_gh2.json"), "w", encoding="utf-8").write(text)
        print(
            name,
            "own layouts," if "solves" in data else "same layouts,",
            len(text) // 1024,
            "KB,",
            os.path.getsize(os.path.join(OUT, name + "_gh2.webp")) // 1024,
            "KB photos",
        )
