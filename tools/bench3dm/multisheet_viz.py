"""One consistent visualiser for multi-sheet layouts (SVG, optional before/after + convergence HTML).

Draws every sheet stacked (solve frame), part ids and rotation, unplaced parts in a tray, collision
regions (solve-geometry intersections, red), free space statistics and utilisation per sheet.
Outputs belong under tools/bench3dm/out (git-ignored): they show customer geometry.

  python multisheet_viz.py --instance I.json --placements P.json --out out/x/layout.svg
  python multisheet_viz.py --instance I.json --placements A.json --after B.json --trace t.json --out out/x/cmp.html
"""

import argparse
import html
import json
import math
from pathlib import Path

from shapely import affinity
from shapely.geometry import Polygon
from shapely.geometry import box
from shapely.ops import unary_union

PAL = [
    "#8ecae6",
    "#ffb703",
    "#90be6d",
    "#f4a261",
    "#cdb4db",
    "#a8dadc",
    "#e9c46a",
    "#b5e48c",
    "#ffafcc",
    "#bde0fe",
]


def solve_poly(part):
    s = part.get("solve") or part

    try:
        p = Polygon(s["outer"], s.get("holes") or [])
        return p if p.is_valid else p.buffer(0)
    except Exception:
        return Polygon(s["outer"]).buffer(0)


def placed(poly, tx, ty, ang):
    return affinity.translate(affinity.rotate(poly, ang, origin=(0, 0), use_radians=True), tx, ty)


def analyse(instance, placements):
    W, H = instance["solve_sheet"]["w"], instance["solve_sheet"]["h"]
    polys = {int(p["id"]): solve_poly(p) for p in instance["parts"]}
    sheets = {}

    for it in placements.get("instances", []):
        if int(it.get("sheet", -1)) < 0:
            continue

        g = placed(polys[int(it["part"])], it["tx"], it["ty"], it["angle_rad"])
        sheets.setdefault(int(it["sheet"]), []).append((int(it["part"]), g, it["angle_rad"]))

    done = {pid for s in sheets.values() for pid, _, _ in s}
    out = {"W": W, "H": H, "sheets": [], "unplaced": sorted(set(polys) - done), "polys": polys}

    for sid in sorted(sheets):
        items = sheets[sid]
        coll = []

        for i in range(len(items)):
            for j in range(i + 1, len(items)):
                a, b = items[i][1], items[j][1]

                if (
                    a.bounds[0] > b.bounds[2]
                    or b.bounds[0] > a.bounds[2]
                    or a.bounds[1] > b.bounds[3]
                    or b.bounds[1] > a.bounds[3]
                ):
                    continue

                x = a.intersection(b)

                if x.area > 1e-6:
                    coll.append((items[i][0], items[j][0], x))

        sheet = box(0, 0, W, H)
        used = unary_union([g for _, g, _ in items])
        oob = used.difference(sheet)
        free = sheet.difference(used)
        ero = free.buffer(-25.0)
        comps = sorted(
            (g.area for g in getattr(ero, "geoms", [ero]) if not g.is_empty), reverse=True
        )
        out["sheets"].append(
            {
                "sid": sid,
                "items": items,
                "coll": coll,
                "oob": oob,
                "util": sum(g.area for _, g, _ in items) / (W * H),
                "free_comp_max": (comps[0] / (W * H)) if comps else 0.0,
                "free_comps": len(comps),
                "xmax": used.bounds[2] if not used.is_empty else 0.0,
            }
        )

    return out


def path(g, ox, oy, H):
    def ring(c):
        return "M" + " L".join(f"{x + ox:.1f},{oy + H - y:.1f}" for x, y in c) + "Z"

    geoms = getattr(g, "geoms", [g])
    d = ""

    for q in geoms:
        if q.is_empty or q.geom_type != "Polygon":
            continue

        d += ring(q.exterior.coords) + "".join(ring(i.coords) for i in q.interiors)

    return d


def svg(instance, placements, title=""):
    a = analyse(instance, placements)
    W, H = a["W"], a["H"]
    gap, tray_w = 260.0, 1500.0
    n = max(len(a["sheets"]), 1)
    total_h = n * (H + gap) + 60
    o = [
        f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="-40 -160 {W + tray_w + 120:.0f} {total_h + 200:.0f}" font-family="sans-serif">'
    ]
    npl = sum(len(s["items"]) for s in a["sheets"])
    ncoll = sum(len(s["coll"]) for s in a["sheets"])
    o.append(
        f'<text x="0" y="-60" font-size="90">{html.escape(title)}  placed {npl}/{len(a["polys"])}  sheets {len(a["sheets"])}  collisions {ncoll}  unplaced {a["unplaced"]}</text>'
    )

    for k, s in enumerate(a["sheets"]):
        oy = k * (H + gap) + 110
        o.append(
            f'<rect x="0" y="{oy}" width="{W}" height="{H}" fill="#fafafa" stroke="#222" stroke-width="6"/>'
        )
        o.append(
            f'<text x="0" y="{oy - 20}" font-size="80">sheet {s["sid"]}: util {100 * s["util"]:.1f}%  parts {len(s["items"])}  '
            f"x_max {s['xmax']:.0f}  largest free comp (25mm erosion) {100 * s['free_comp_max']:.2f}% of {s['free_comps']}</text>"
        )

        for pid, g, ang in s["items"]:
            o.append(
                f'<path d="{path(g, 0, oy, H)}" fill="{PAL[pid % len(PAL)]}" fill-opacity="0.75" stroke="#333" stroke-width="3" fill-rule="evenodd"/>'
            )

        for pid, g, ang in s["items"]:
            c = g.representative_point()
            fs = max(34, min(90, math.sqrt(g.area) / 6))
            o.append(
                f'<text x="{c.x:.0f}" y="{oy + H - c.y:.0f}" font-size="{fs:.0f}" text-anchor="middle">{pid}'
                f'<tspan font-size="{fs * 0.55:.0f}" fill="#555"> {math.degrees(ang) % 360:.0f}°</tspan></text>'
            )

        for i, j, x in s["coll"]:
            o.append(
                f'<path d="{path(x, 0, oy, H)}" fill="#e00" stroke="#900" stroke-width="5"><title>{i} x {j}: {x.area:.0f} mm2</title></path>'
            )

        if not s["oob"].is_empty:
            o.append(
                f'<path d="{path(s["oob"], 0, oy, H)}" fill="#c0f" stroke="#609" stroke-width="5"/>'
            )

    # tray of unplaced parts
    ty = 110.0
    o.append(f'<text x="{W + 80}" y="{ty - 20:.0f}" font-size="80">unplaced</text>')

    for pid in a["unplaced"]:
        g = a["polys"][pid]
        b = g.bounds
        g2 = affinity.translate(g, -b[0], -b[1])
        hh = b[3] - b[1]
        o.append(
            f'<path d="{path(g2, W + 80, ty, hh)}" fill="#ddd" stroke="#b00" stroke-width="4" fill-rule="evenodd"/>'
        )
        o.append(
            f'<text x="{W + 100}" y="{ty + hh / 2:.0f}" font-size="70">{pid} ({b[2] - b[0]:.0f}x{hh:.0f})</text>'
        )
        ty += hh + 60

    o.append("</svg>")

    return "\n".join(o), a


def trace_svg(trace):
    """trace: list of {"t": seconds|round, "loss": float, "placed": int} -> small convergence chart."""

    if not trace:
        return ""

    xs = [float(p.get("t", i)) for i, p in enumerate(trace)]
    ys = [math.log10(max(float(p.get("loss", 0.0)), 1e-3)) for p in trace]
    x0, x1, y0, y1 = min(xs), max(xs) or 1.0, min(ys), max(ys)

    def sx(x):
        return 60 + 820 * (x - x0) / max(x1 - x0, 1e-9)

    def sy(y):
        return 260 - 220 * (y - y0) / max(y1 - y0, 1e-9)

    pts = " ".join(f"{sx(x):.1f},{sy(y):.1f}" for x, y in zip(xs, ys))

    return (
        f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 900 300" style="max-width:900px;font-family:sans-serif">'
        f'<rect width="900" height="300" fill="#fff" stroke="#aaa"/><polyline points="{pts}" fill="none" stroke="#06c" stroke-width="1.5"/>'
        f'<text x="60" y="290" font-size="12">{x0:.0f} .. {x1:.0f} (x)   log10(loss) {y0:.2f} .. {y1:.2f}</text></svg>'
    )


def png(instance, placements, out, title=""):
    """Raster twin of svg() (matplotlib) for quick inspection."""
    import matplotlib

    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    from matplotlib.patches import PathPatch
    from matplotlib.path import Path as MP

    a = analyse(instance, placements)
    W, H = a["W"], a["H"]
    n = max(len(a["sheets"]), 1)
    fig, axes = plt.subplots(n, 1, figsize=(20, 6.9 * n), squeeze=False)

    def patch(g, **kw):
        vs, cs = [], []

        for q in getattr(g, "geoms", [g]):
            if q.is_empty or q.geom_type != "Polygon":
                continue

            for r in [q.exterior] + list(q.interiors):
                c = list(r.coords)
                vs += c
                cs += [MP.MOVETO] + [MP.LINETO] * (len(c) - 2) + [MP.CLOSEPOLY]

        return PathPatch(MP(vs, cs), **kw) if vs else None

    for ax, s in zip(axes[:, 0], a["sheets"]):
        ax.add_patch(plt.Rectangle((0, 0), W, H, fill=False, ec="k", lw=1.5))

        for pid, g, ang in s["items"]:
            p = patch(g, fc=PAL[pid % len(PAL)], ec="#333", lw=0.6, alpha=0.8)

            if p:
                ax.add_patch(p)

            c = g.representative_point()
            ax.text(c.x, c.y, f"{pid}", ha="center", va="center", fontsize=9)

        for i, j, x in s["coll"]:
            p = patch(x, fc="#e00", ec="#900", lw=1.0)

            if p:
                ax.add_patch(p)

        if not s["oob"].is_empty:
            p = patch(s["oob"], fc="#c0f", ec="#609")

            if p:
                ax.add_patch(p)

        # squeeze resume states stand in columns wider than the sheet: show the overhang, do not
        # clip it
        ax.set_xlim(-30, max(W, s["xmax"]) + 30)
        ax.set_ylim(-30, H + 30)
        ax.set_aspect("equal")
        ax.axis("off")
        ax.set_title(
            f"sheet {s['sid']}: util {100 * s['util']:.1f}%  parts {len(s['items'])}  collisions {len(s['coll'])}",
            fontsize=11,
            loc="left",
        )

    npl = sum(len(s["items"]) for s in a["sheets"])
    fig.suptitle(f"{title}  placed {npl}/{len(a['polys'])}  unplaced {a['unplaced']}", fontsize=13)
    fig.tight_layout()
    fig.savefig(out, dpi=70)
    plt.close(fig)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--instance", required=True)
    ap.add_argument("--placements", required=True)
    ap.add_argument("--after")
    ap.add_argument("--trace")
    ap.add_argument("--out", required=True)
    ap.add_argument("--title", default="")
    a = ap.parse_args()
    inst = json.loads(Path(a.instance).read_text())
    s1, an = svg(
        inst, json.loads(Path(a.placements).read_text()), a.title or Path(a.placements).parent.name
    )
    out = Path(a.out)
    out.parent.mkdir(parents=True, exist_ok=True)

    if out.suffix == ".png":
        png(
            inst,
            json.loads(Path(a.placements).read_text()),
            out,
            a.title or Path(a.placements).parent.name,
        )
    elif out.suffix == ".svg":
        out.write_text(s1)
    else:
        body = ["<html><body style='font-family:sans-serif'><h3>before</h3>", s1]

        if a.after:
            s2, _ = svg(inst, json.loads(Path(a.after).read_text()), Path(a.after).parent.name)
            body += ["<h3>after</h3>", s2]

        if a.trace:
            body += ["<h3>convergence</h3>", trace_svg(json.loads(Path(a.trace).read_text()))]

        out.write_text("\n".join(body) + "</body></html>")

    for s in an["sheets"]:
        print(
            f"sheet {s['sid']}: util {s['util']:.4f} parts {len(s['items'])} coll {len(s['coll'])} xmax {s['xmax']:.0f} freecomp {s['free_comp_max']:.4f}/{s['free_comps']}"
        )

    print("unplaced", an["unplaced"])


if __name__ == "__main__":
    main()
