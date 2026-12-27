"""The fixed instances of the solver test (bench_sets.json): download, check, turn into `opennest.job/1`.

Every job also says how it is measured: `measure` = "length" for a strip (only the length along x counts), "sheets" else.
Sizes: strips are scaled to a height of 1000, so that one tolerance serves all; the other jobs keep their units.
"""

import hashlib
import json
import math
import urllib.request
from pathlib import Path

import few_jobs

HERE = Path(__file__).resolve().parent
HEIGHT = 1000.0


def sets():
    return json.loads((HERE / "bench_sets.json").read_text())


def select(names):
    """dev, held, slow, strips, sheets (the parts of dev), quick, few, few_held, or names separated by commas."""
    everything = sets()["instances"]
    dev = [i for i in everything if i["set"] == "dev"]
    groups = {
        "dev": dev,
        "held": [i for i in everything if i["set"] == "held"],
        "slow": [i for i in everything if i["set"] == "slow"],
        "few": [i for i in everything if i["set"] == "few"],
        "few_held": [i for i in everything if i["set"] == "few_held"],
        "strips": [i for i in dev if i["kind"] == "strip"],
        "sheets": [i for i in dev if i["kind"] != "strip"],
        "quick": [i for i in dev if i["name"] in QUICK],
    }
    by_name, out = {i["name"]: i for i in everything}, []

    for name in names.split(","):
        if name not in groups and name not in by_name:
            raise SystemExit(f"unknown instance {name}")

        out += groups.get(name) or [by_name[name]]

    return out


QUICK = ("albano", "swim", "mao", "table", "stepladder", "bins_trousers")


def fetch(folder, instances):
    """Loads what is missing, at the commit named in the file, and checks every file against its sum."""
    sources = sets()["sources"]

    for i in instances:
        path, s = file_of(folder, i), sources[i["source"]]

        if "repo" not in s:  # made by few_jobs.py, or a file that is only on this computer
            if "sha256" in i and (
                not path.exists() or hashlib.sha256(path.read_bytes()).hexdigest() != i["sha256"]
            ):
                raise SystemExit(f"{i['name']} needs the local file {path}: {s['note']}")
        elif not path.exists():
            url = f"{s['repo'].replace('github.com', 'raw.githubusercontent.com')}/{s['commit']}/{s['folder']}/{i['file']}"
            path.parent.mkdir(parents=True, exist_ok=True)
            data = urllib.request.urlopen(url, timeout=60).read()

            if hashlib.sha256(data).hexdigest() != i["sha256"]:
                raise SystemExit(f"{url} is not the file the test was fixed with")

            path.write_bytes(data)


def file_of(folder, instance):
    return Path(folder) / instance["source"] / instance["file"]


def area(ring):
    return 0.5 * sum(a[0] * b[1] - b[0] * a[1] for a, b in zip(ring, ring[1:] + ring[:1]))


def clean(points, left=True):
    """Open ring without repeated points, counter-clockwise when `left`."""
    ring = []

    for x, y in points:
        if not ring or math.dist(ring[-1], (x, y)) > 1e-9:
            ring.append([float(x), float(y)])

    while len(ring) > 1 and math.dist(ring[0], ring[-1]) <= 1e-9:
        ring.pop()

    return ring if (area(ring) > 0) == left else ring[::-1]


def rect(w, h):
    return [[0.0, 0.0], [w, 0.0], [w, h], [0.0, h]]


def steps(angles):
    """Number of equal steps of a full turn; angles in degrees."""
    n = len(angles)

    if any(abs(v - k * 360.0 / n) > 1e-6 for k, v in enumerate(sorted(angles))):
        raise ValueError(f"angles {angles} are not equal steps from 0")

    return n


def part_area(p):
    return abs(area(p["outer"])) - sum(abs(area(h)) for h in p["holes"])


def enough(parts, sheet):
    """Sheets of one size: 1.6 times the area of the parts and one more."""
    return math.ceil(1.6 * sum(part_area(p) * p["qty"] for p in parts) / abs(area(sheet))) + 1


def sparrow_parts(d, scale=1.0):
    parts = []

    for i, it in enumerate(d["items"]):
        rotation = (it.get("orientation") or {}).get("rotation") or {"mode": "continuous"}
        shape = it["shape"]["data"]
        shape = shape if isinstance(shape, dict) else {"outer": shape, "inner": []}
        parts.append(
            {
                "id": i,
                "qty": int(it["demand"]),
                "rotations": 0 if rotation["mode"] == "continuous" else steps(rotation["angles"]),
                "outer": clean([(x * scale, y * scale) for x, y in shape["outer"]]),
                "holes": [],
            }
        )

    return parts


def strip(d, _):
    k = HEIGHT / d["strip_height"]
    parts = sparrow_parts(d, k)
    longest = max(math.dist(p, q) for part in parts for p in part["outer"] for q in part["outer"])
    length = 3.0 * sum(part_area(p) * p["qty"] for p in parts) / HEIGHT + longest

    return parts, [{"count": 1, "outer": rect(length, HEIGHT), "holes": []}], 0.0, 0.0


def bins(d, i):
    """Square sheets, `bin` times as large as the largest side of a part (Martinez-Sykora et al. 2017)."""
    parts = sparrow_parts(d)
    side = i["bin"] * max(max(v) - min(v) for p in parts for v in zip(*p["outer"]))
    k = HEIGHT / side

    for p in parts:
        p["outer"] = [[x * k, y * k] for x, y in p["outer"]]

    sheet = rect(HEIGHT, HEIGHT)

    return parts, [{"count": enough(parts, sheet), "outer": sheet, "holes": []}], 0.0, 0.0


def hides(d, _):
    """Leather hides with holes, each in stock once. Every quality zone counts as a defect that parts keep off."""
    sheets = [
        {
            "count": 1,
            "outer": clean(b["shape"]["data"]["outer"]),
            "holes": [clean(h) for h in b["shape"]["data"].get("inner") or []]
            + [clean(z["shape"]["data"]) for z in b["zones"]],
        }
        for b in d["bins"]
    ]

    return sparrow_parts(d), sheets, 0.0, 0.0


def packingsolver(d, _):
    def ring(s, left=True):
        if "elements" in s:
            if any(e["type"] != "LineSegment" for e in s["elements"]):
                raise ValueError("arcs are not supported")

            return clean([(e["start"]["x"], e["start"]["y"]) for e in s["elements"]], left)

        if s["type"] == "rectangle":
            return rect(s["width"], s["height"])

        return clean([(v["x"], v["y"]) for v in s["vertices"]], left)

    parts = []

    for i, it in enumerate(d["item_types"]):
        (shape,) = it.get("shapes") or [it]
        angles = it.get("allowed_rotations")
        parts.append(
            {
                "id": i,
                "qty": it.get("copies", 1),
                "rotations": steps([a["start"] for a in angles]) if angles else 0,
                "outer": ring(shape),
                "holes": [
                    h for h in (ring(h, False) for h in shape.get("holes") or []) if len(h) > 2
                ],
            }
        )

    kinds = sorted((ring(b) for b in d["bin_types"]), key=lambda r: abs(area(r)))
    need, sheets = 1.6 * sum(part_area(p) * p["qty"] for p in parts), []

    if len(kinds) == 1:
        sheets = [{"count": enough(parts, kinds[0]), "outer": kinds[0], "holes": []}]

    while (
        len(sheets) < len(kinds) or sum(abs(area(s["outer"])) * s["count"] for s in sheets) < need
    ):  # several sizes: in turn, small first
        sheets.append({"count": 1, "outer": kinds[len(sheets) % len(kinds)], "holes": []})

    return (
        parts,
        sheets,
        float((d.get("parameters") or {}).get("item_item_minimum_spacing") or 0),
        float(max(b.get("item_bin_minimum_spacing") or 0 for b in d["bin_types"])),
    )


def jp2(text, _):
    """Cut from full sheets of 1000 x 1000: a layout without waste exists. Quarter turns, as in the papers."""
    v = [float(x) for x in text.split()]
    n, w, h, k, parts = int(v[0]), v[1], v[2], 3, []

    for i in range(n):
        m = int(v[k])
        parts.append(
            {
                "id": i,
                "qty": 1,
                "rotations": 4,
                "outer": clean(
                    list(zip(v[k + 1 : k + 1 + 2 * m : 2], v[k + 2 : k + 2 + 2 * m : 2]))
                ),
                "holes": [],
            }
        )
        k += 1 + 2 * m

    return parts, [{"count": enough(parts, rect(w, h)), "outer": rect(w, h), "holes": []}], 0.0, 0.0


def plates(d, i):
    """Flat plates of a timber or cardboard model at its real size, numbers `take` of the list, largest first."""
    first, last = i["take"]
    parts = [
        {
            "id": k,
            "qty": i.get("copies", 1),
            "rotations": 0,
            "outer": clean(p["outer"]),
            "holes": [clean(h, False) for h in p["holes"]],
        }
        for k, p in enumerate(d[i["model"]][first:last])
    ]
    sheet = rect(few_jobs.W, few_jobs.H)

    return parts, [{"count": enough(parts, sheet), "outer": sheet, "holes": []}], i["spacing"], 0.0


def generated(_, i):
    parts, sheet, spacing, _ = few_jobs.make(i)
    return parts, [{"count": enough(parts, sheet), "outer": sheet, "holes": []}], spacing, 0.0


def few(job, instance):
    """Jobs of a few parts a sheet also say how many sheets the area needs, and the smallest number that is known to suffice."""

    if instance["set"].startswith("few"):
        (sheet,) = job["sheets"]
        job["bound"] = math.ceil(
            sum(part_area(p) * p["qty"] for p in job["parts"]) / abs(area(sheet["outer"])) - 1e-6
        )
        job["best"] = instance["best"]

    return job


def build(folder, instance):
    text = "" if instance["source"] == "generated" else file_of(folder, instance).read_text()
    kind = instance["kind"]
    make = {
        "strip": strip,
        "bins": bins,
        "hides": hides,
        "sheets": packingsolver,
        "jp2": jp2,
        "plates": plates,
        "cut": generated,
        "strips": generated,
    }[kind]
    parts, sheets, spacing, margin = make(
        text if kind == "jp2" else json.loads(text or "0"), instance
    )

    return few(
        {
            "schema": "opennest.job/1",
            "name": instance["name"],
            "measure": "length" if kind == "strip" else "sheets",
            "units": "units",
            "spacing": spacing,
            "margin": margin,
            "parts": parts,
            "sheets": sheets,
        },
        instance,
    )
