"""Solves the jobs of same_layout_test.py (JSON on standard input) with compas_nest, and with the worker of the MCP server.

Runs with a Python that has compas_nest. The settings below are those of the C# class Nesting: compas_nest has other defaults.
"""

import json
import math
import sys


def polyline(ring):
    from compas.geometry import Polyline

    return Polyline([[x, y, 0.0] for x, y in [*ring, ring[0]]])


def steps(job):
    """-1 = 4 steps, and any angle with Collision."""
    turns = job["set"]["rotations"]

    return turns if turns >= 0 else 0 if job["solver"] == 1 else 4


def solver(job):
    from compas_nest import opennest
    from compas_nest import opennest_collision
    from compas_nest import opennest_constructive

    s, turns, order = job["set"], steps(job), ("off", "loose", "strict")[job["set"]["order"]]
    common = {
        "spacing": s["spacing"],
        "sheet_spacing": max(s["margin"], s["spacing"] / 2) if s["margin"] >= 0 else None,
        "seed": s["seed"],
        "kerf": s["kerf"],
        "tidy": bool(s["tidy"]),
        "exact_fit": bool(s["exact_fit"]),
        "verbose": False,
    }

    if job["solver"] == 0:
        return opennest(
            generations=s["generations"],
            rotations=turns or 4,
            use_holes=bool(s["use_holes"]),
            smart_rotations=True,
            curve_tolerance=0.0,
            thin_outlines=True,
            input_order=order,
            **common,
        )

    if job["solver"] == 1:
        return opennest_collision(
            iterations=s["rounds"],
            num_rotations=turns or 3600,
            part_holes_mode=s["use_holes"],
            pole_max=48,
            final_compact=1,
            **common,
        )

    return opennest_constructive(
        time_budget_secs=0,
        rotations=turns or 8,
        align_rotations=not turns,
        mirror=bool(s["mirror"]),
        restarts=s["restarts"],
        workers=s["threads"],
        layout_search=bool(s["layout_search"]),
        use_holes=bool(s["use_holes"]),
        input_order=order,
        **common,
    )


def solve(job):
    from compas_nest import check_cuts
    from compas_nest import nest_geo
    from compas_nest import nest_sheets

    geo, sheets = nest_geo(), nest_sheets()

    for sheet in job["sheets"]:
        sheets.add_sheet(
            polyline(sheet["rings"][0]),
            holes=[polyline(r) for r in sheet["rings"][1:]],
            count=sheet["copies"],
            grain=sheet.get("grain", 0),
        )

    for part in job["parts"]:
        geo.add_part(
            polyline(part["rings"][0]),
            holes=[polyline(r) for r in part["rings"][1:]],
            copies=part["copies"],
            rotations=part["rotations"] or (0 if "grain" in part else steps(job)),
            grain=part.get("grain"),
            not_opposite=part.get("not_opposite", False),
        )

    result, rows, copies = solver(job).solve(geo, sheets), [], {}

    for p in result.placements:
        copy = copies[p["part_index"]] = copies.get(p["part_index"], -1) + 1

        if p["sheet_id"] < 0:
            rows.append([p["part_index"], copy, -1])
            continue

        m = result.transformation(p).matrix
        rows.append(
            [
                p["part_index"],
                copy,
                p["sheet_id"],
                m[0][0],
                m[0][1],
                m[1][0],
                m[1][1],
                m[0][3],
                m[1][3],
            ]
        )

    found = check_cuts(result, kerf=3).findings

    return [*rows, [-2, len(found), sum(f.level == 1 for f in found)]]


def mcp(job, repeat):
    """The worker of the MCP server and compas_nest with the settings the worker is said to use."""
    from threading import Event

    from compas_nest import nest_geo
    from compas_nest import nest_sheets
    from compas_nest import opennest
    from opennest_mcp import worker

    s = job["set"]
    data = {
        "solver": "nfp",
        "spacing": s["spacing"],
        "margin": s["margin"],
        "seconds": 600,
        "threads": 2,
        "input_order": "off",
        "seed": s["seed"],
        "use_holes": bool(s["use_holes"]),
        "tidy": True,
        "sheets": [
            {"outline": x["rings"][0], "holes": x["rings"][1:], "count": 1}
            for x in job["sheets"]
            for _ in range(x["copies"])
        ],
        "parts": [
            {
                "outline": x["rings"][0],
                "holes": x["rings"][1:],
                "copies": x["copies"],
                "rotations": x["rotations"],
            }
            for x in job["parts"]
        ],
    }

    if repeat:
        return worker.run(data, Event())["placements"]

    geo, sheets = nest_geo(), nest_sheets()

    for x in data["sheets"]:
        sheets.add_sheet(polyline(x["outline"]), holes=[polyline(h) for h in x["holes"]])

    for x in data["parts"]:
        geo.add_part(
            polyline(x["outline"]),
            holes=[polyline(h) for h in x["holes"]],
            copies=x["copies"],
            rotations=x["rotations"],
        )

    result = opennest(
        spacing=s["spacing"],
        sheet_spacing=s["margin"],
        seed=s["seed"],
        use_holes=bool(s["use_holes"]),
        verbose=False,
    ).solve(geo, sheets)

    return [
        [p["part_index"], p["sheet_id"], p["tx"], p["ty"], p["angle"]] for p in result.placements
    ]


if __name__ == "__main__":
    jobs = json.load(sys.stdin)
    out = {"python": [solve(job) for job in jobs]}

    try:
        out["mcp"] = [mcp(jobs[0], True), mcp(jobs[0], False)]
    except ImportError as error:
        out["mcp_missing"] = str(error)

    assert all(math.isfinite(v) for rows in out["python"] for row in rows for v in row)
    json.dump(out, sys.stdout)
