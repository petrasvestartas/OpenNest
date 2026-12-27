"""Runs one job of a compas_nest engine in a process of its own.

A process keeps the solver away from the server: it can always be stopped, a crash does not end the server, thread
limits hold, and nothing an engine prints can reach the protocol on stdout.

The first line on stdin is the job as JSON. After that, the line `cancel` asks for the best layout so far, and a
closed stdin (the server is gone) ends the process. The answer is one line of JSON on the original stdout.
"""

import json
import os
import sys
import threading
from collections.abc import Callable


def main() -> None:
    answer = os.fdopen(os.dup(1), "w", encoding="utf-8")
    os.dup2(2, 1)  # everything else that is printed goes to stderr
    sys.stdout = sys.stderr
    # Read commands from a copy of stdin and leave an empty one in its place: on Windows, a library that is loaded while
    # a thread waits for input on stdin would wait as well, until the next command.
    commands = os.fdopen(os.dup(0), encoding="utf-8")
    empty = os.open(os.devnull, os.O_RDONLY)
    os.dup2(empty, 0)
    os.close(empty)
    line = commands.readline()
    if not line:
        return
    stop = threading.Event()

    def listen() -> None:
        for command in commands:
            if command.strip() == "cancel":
                stop.set()
        os._exit(3)

    threading.Thread(target=listen, daemon=True).start()
    try:
        out = run(json.loads(line), stop)
    except Exception as error:  # reported to the server, which decides what the caller sees
        out = {"error": str(error) or type(error).__name__, "expected": isinstance(error, ValueError)}
    answer.write(json.dumps(out) + "\n")
    answer.flush()
    os._exit(0)  # do not wait for threads of an engine


def run(data: dict, stop: threading.Event) -> dict:
    import time

    from compas.geometry import Polyline
    from compas_nest import nest_geo
    from compas_nest import nest_sheets

    def polyline(ring: list) -> Polyline:
        return Polyline([[x, y, 0.0] for x, y in [*ring, ring[0]]])

    if data["solver"] == "cut_lines":
        from compas_nest import cut_lines

        out = []
        for rings in data["rings"]:  # sheet by sheet, all of them start at (0, 0)
            cut = cut_lines([polyline(r) for r in rings], tolerance=data["tolerance"])
            out.append(
                {
                    "lines": [[[p.x, p.y] for p in line.points] for line in cut.polylines],
                    "shared": [[[p.x, p.y] for p in (line.start, line.end)] for line in cut.shared],
                    "report": [cut.length_before, cut.length_after, cut.starts_before, cut.tolerance],
                }
            )
        return {"sheets": out}

    if data["solver"] == "labels":
        return _labels(data, polyline)

    geo = nest_geo()
    for p in data["parts"]:
        geo.add_part(polyline(p["outline"]), holes=[polyline(h) for h in p["holes"]], copies=p["copies"], rotations=p["rotations"])

    if data["solver"] == "pack":
        from compas_nest import pack

        result = pack(geo, columns=data["columns"], gap_x=data["gap"], gap_y=data["gap"], max_width=data["max_width"])
    else:
        sheets = nest_sheets()
        for s in data["sheets"]:
            sheets.add_sheet(polyline(s["outline"]), holes=[polyline(h) for h in s["holes"]], count=s["count"])
        handle = _solver(data).start(geo, sheets)
        while handle.is_running():
            if stop.is_set():
                handle.cancel()
            time.sleep(0.02)
        result = handle.wait()
    return {
        "placements": [[p["part_index"], p["sheet_id"], p["tx"], p["ty"], p["angle"]] for p in result.placements],
        "overlaps": result.overlaps or 0,
    }


def _labels(data: dict, polyline: Callable) -> dict:
    """A place for one text per placed copy, on sheets that all start at (0, 0)."""
    import warnings

    from compas.geometry import Polyline
    from compas_nest import nest_geo
    from compas_nest import nest_result
    from compas_nest import part_labels
    from compas_nest import text_to_polylines

    geo, placements = nest_geo(), []
    for i, (part, sheet, tx, ty, angle, _) in enumerate(data["placements"]):  # each copy has its own text, so it is its own part here
        p = data["parts"][part]
        marks = [Polyline([[x, y, 0.0] for x, y in m]) for m in p["marks"]]
        geo.add_part(polyline(p["outline"]), holes=[polyline(h) for h in p["holes"]], attributes=marks)
        placements.append({"part_index": i, "sheet_id": sheet, "angle": angle, "tx": tx, "ty": ty})
    count = max(p["sheet_id"] for p in placements) + 1
    names = [text for *_, text in data["placements"]]
    with warnings.catch_warnings():
        warnings.simplefilter("ignore")  # parts without room are told by what is missing in the answer
        layout, height = nest_result(placements, geo, [(0.0, 0.0)] * count, count), data["shown_height"]
        found = part_labels(layout, names=names)
        shown = part_labels(layout, names=names, height=height, min_height=height / 7)

    def listed(labels: list) -> list:
        return [
            [
                label["part_index"],
                label["frame"].point.x,
                label["frame"].point.y,
                label["angle"],
                label["height"],
                [[[p.x, p.y] for p in line.points] for line in label["polylines"]],
            ]
            for label in labels
        ]

    def strokes(text: str) -> list:
        return [line.points for line in text_to_polylines(text)]

    box = strokes("\x01")  # what the font draws in place of a character it does not have
    return {
        "labels": listed(found),
        "shown": listed(shown),
        "unknown": "".join(c for c in sorted(set("".join(names))) if not c.isspace() and strokes(c) == box),
    }


def _solver(data: dict):  # noqa: ANN202 - one of three classes
    common = {
        "spacing": data["spacing"],
        "sheet_spacing": data["margin"],
        "time_budget_secs": data["seconds"],
        "tidy": data["tidy"],
        "verbose": False,
    }
    if data.get("seed") is not None:
        common["seed"] = data["seed"]
    holes = data.get("use_holes", True)
    free = {"rotations": 0}  # parts without their own number; collision has any angle as default
    if data["solver"] == "nfp":
        from compas_nest import opennest

        return opennest(input_order=data["input_order"], use_holes=holes, **free, **common)
    if data["solver"] == "collision":
        from compas_nest import opennest_collision

        return opennest_collision(n_threads=data["threads"], part_holes_mode=int(holes), **common)
    from compas_nest import opennest_constructive

    # as in Grasshopper; the first layout, with every part that fits, is there after a fraction of a second
    # restarts: with an order there is no layout search, and a small job shall not take the whole time
    return opennest_constructive(workers=data["threads"], layout_search=True, restarts=4, input_order=data["input_order"], use_holes=holes, **free, **common)


if __name__ == "__main__":
    main()
