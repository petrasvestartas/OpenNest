"""Photos of the real Grasshopper components for the players.

photos.py <list.json> [names]       writes which object is needed in which state (value, message); a small Rhino tool takes the photos
photos.py pack <list.json> <folder> makes one picture per player from them
"""

import glob
import hashlib
import json
import os
import sys

import ghx
import numpy as np
from PIL import Image

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))


def text(v):
    return str(v)


def states(data, n):
    """[{key, kind, ...}] of a node of a player."""
    out = []
    controls = [c for s in data["solves"] for c in s["controls"]]
    mine = next((c for c in controls if c.get("node") == n["id"]), None)
    layouts = [layout for s in data["solves"] for layout in s["layouts"].values()]

    if n["k"] == "slider":
        out = [
            {"key": text(v), "kind": "slider", "value": float(v)}
            for v in (mine["v"] if mine else [n["v"]])
        ]
    elif n["k"] == "toggle":
        out = [{"key": k, "kind": "toggle", "value": v} for k, v in (("False", 0), ("True", 1))]
    elif n["k"] == "panel":
        texts = (
            [text(v) for v in mine["v"]]
            if mine
            else [n["v"]]
            + [
                layout["panels"][str(n["id"])]
                for layout in layouts
                if str(n["id"]) in layout.get("panels", {})
            ]
        )
        out = [{"key": t, "kind": "panel", "text": t} for t in dict.fromkeys(texts)]

        if len(out) == 1:  # its text never changes: photographed as it stands in the file
            out[0]["kind"] = "plain"
    elif n["k"] == "comp":
        texts = [n.get("msg") or ""] + [
            layout["msg"][str(n["id"])]
            for layout in layouts
            if str(n["id"]) in layout.get("msg", {})
        ]
        out = [{"key": t, "kind": "message", "text": t} for t in dict.fromkeys(texts)]

        for c in controls:
            if c.get("opt") and c["opt"][0] == n["id"]:
                out += [
                    {"key": f"{c['opt'][1]}={v}", "kind": "option", "index": int(v)} for v in c["v"]
                ]

    return out or [{"key": "", "kind": "plain"}]


Z, MARGIN = (
    3,
    100,
)  # pixels per unit of the canvas; empty border that Grasshopper adds to every picture


def cut_out(name):
    """Colour and transparency from the photos on white and on black."""
    w, b = (np.asarray(Image.open(f"{name}_{k}.png").convert("RGB")).astype(float) for k in "wb")
    a = (1 - (w - b).mean(2) / 255).clip(0, 1)
    c = np.where(a[..., None] > 0.004, b / np.maximum(a[..., None], 0.004), 0).clip(0, 255)

    return Image.fromarray(np.dstack([c, a * 255]).round().astype("uint8"), "RGBA").crop(
        (MARGIN, MARGIN, w.shape[1] - MARGIN, w.shape[0] - MARGIN)
    )


def pack(jobs, folder):
    """One picture with all photos of a player and the place of each: docs/assets/players/<name>_gh1.webp and .json."""

    for f in jobs:
        info, places, tiles, cut = (
            json.load(open(os.path.join(folder, f["name"] + ".json"))),
            {},
            [],
            {},
        )

        for o in f["objects"]:
            for i, s in enumerate(o["states"]):
                key = f"{f['name']}_{o['id']}_{i}"
                im, (dx, dy, _, _) = cut_out(os.path.join(folder, key)), info["photos"][key]["at"]
                x0, y0, x1, y1 = im.getchannel("A").point(lambda v: 255 if v > 3 else 0).getbbox()

                if s["kind"] == "slider":  # where the name ends and the rail begins
                    row = [im.getpixel((x, (y0 + y1) // 2 + 20))[0] for x in range(x0 + 20, x1)]
                    cut[o["id"]] = round(
                        (x0 + 20 + next(k for k, v in enumerate(row) if v < 90)) / Z + dx, 1
                    )

                tiles.append(
                    (im.crop((x0, y0, x1, y1)), o["id"], s["key"], dx + x0 / Z, dy + y0 / Z)
                )

        tiles.sort(key=lambda t: -t[0].height)
        wide, x, y, row, spots = max(1200, max(t[0].width for t in tiles)), 0, 0, 0, []

        for t in tiles:
            if x + t[0].width > wide:
                x, y, row = 0, y + row + 2, 0

            spots.append((x, y))
            x, row = x + t[0].width + 2, max(row, t[0].height)

        sheet = Image.new("RGBA", (wide, y + row))

        for (im, node, key, dx, dy), at in zip(tiles, spots):
            sheet.paste(im, at)
            places.setdefault(node, {})[key] = [*at, *im.size, round(dx, 2), round(dy, 2)]

        path = os.path.join(ROOT, "docs", "assets", "players", f["name"] + "_gh1")
        sheet.save(path + ".webp", lossless=True, quality=100, method=6)
        mark = hashlib.sha1(open(path + ".webp", "rb").read()).hexdigest()[:8]
        json.dump(
            {
                "f": f["name"] + "_gh1.webp?" + mark,
                "z": Z,
                "s": list(sheet.size),
                "cut": cut,
                "n": places,
            },
            open(path + ".json", "w"),
            separators=(",", ":"),
            ensure_ascii=False,
        )
        print(f["name"], len(tiles), "photos", os.path.getsize(path + ".webp") // 1024, "KB")


if __name__ == "__main__":
    if sys.argv[1] == "pack":  # pack <list.json> <folder with the photos>
        pack(json.load(open(sys.argv[2])), sys.argv[3])
        sys.exit()

    only = sys.argv[2:]
    files = []

    for f in sorted(glob.glob(os.path.join(ROOT, "docs", "assets", "players", "*.json"))):
        if f.endswith(("_gh1.json", "_gh2.json")):
            continue

        data = json.load(open(f))

        if "nodes" not in data or only and data["id"] not in only:
            continue

        path = os.path.join(ROOT, "docs", "components", "files", data["file"].split("files/")[-1])
        nodes, _ = ghx.read(path)
        files.append(
            {
                "name": data["id"],
                "file": "Z:" + path.replace("/", "\\"),
                "objects": [
                    {"id": str(n["id"]), "guid": nodes[n["id"]].guid, "states": states(data, n)}
                    for n in data["nodes"]
                ],
            }
        )

    json.dump(files, open(sys.argv[1], "w"), indent=1)
    print(
        len(files),
        "files",
        sum(len(f["objects"]) for f in files),
        "objects",
        sum(len(o["states"]) for f in files for o in f["objects"]),
        "photos",
    )
