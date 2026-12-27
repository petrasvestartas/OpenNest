"""Puts the components of a player in clean columns: inputs | sheets and parts | options | solver | results.

Equal left edges and equal gaps in a column, no wire through a component. The heights are chosen so that the wires run as level as
possible. gen_players.py and gh2.py call align(); a file that is already aligned stays as it is, apart from the place on the canvas.

align.py            aligns the stored players anew
"""

import glob
import hashlib
import itertools
import json
import os
import re
import sys

GAP, WIDE, EDGE = (
    26,
    76,
    60,
)  # smallest gap in a column (a message has room below a component), gap between columns, margin
FREE = ("param", "slider", "toggle", "panel")


def port(n, side, k):
    rows = n.get(side)
    return rows[k]["y"] if rows else n.get("py", n["b"][1] + n["b"][3] / 2)


def columns(nodes, wires):
    """Every object stands just left of the first one it feeds; options stand between the parts and the solver."""
    ids, col = {n["id"]: n for n in nodes}, {}
    after = {i: [w[2] for w in wires if w[0] == i] for i in ids}
    before = {i: [w[0] for w in wires if w[2] == i] for i in ids}

    def depth(i):  # longest way from the start
        return 1 + max((depth(j) for j in before[i]), default=-1)

    def place(i):
        if i not in col:
            col[i] = (
                min((place(j) - 1 for j in after[i]), default=depth(i))
                if ids[i]["k"] in FREE and after[i] or not before[i] and after[i]
                else depth(i)
            )

        return col[i]

    for i in ids:
        place(i)

    for i, n in ids.items():
        if (
            n["nm"] == "NestOptions"
        ):  # a column of its own: what feeds the solver as well goes one to the left
            for j, m in ids.items():
                if (
                    j != i
                    and col[j] == col[i]
                    and any(k in after[i] for k in after[j])
                    and m["k"] != "toggle"
                ):
                    col[j] -= 1

                    for k in before[j]:
                        col[k] = min(col[k], col[j] - 1)

    low = {c: k for k, c in enumerate(sorted(set(col.values())))}
    out = [[] for _ in low]

    for i in ids:
        out[low[col[i]]].append(i)

    return out


def path(a, b, steps=24):
    """The curve of a wire, a little wider than both versions of Grasshopper draw it."""
    d = max(abs(b[0] - a[0]) * 0.5, abs(b[1] - a[1]) * 0.75)

    for k in range(1, steps):
        t = k / steps
        u = 1 - t
        yield (
            u**3 * a[0] + 3 * u * u * t * (a[0] + d) + 3 * u * t * t * (b[0] - d) + t**3 * b[0],
            u * u * (1 + 2 * t) * a[1] + t * t * (3 - 2 * t) * b[1],
        )


def crossings(p, q):
    """How often the curve p changes from above q to below it."""
    x0, x1 = max(p[0][0], q[0][0]), min(p[-1][0], q[-1][0])

    if x1 - x0 < 10:
        return 0

    side, n, i, j = 0, 0, 0, 0

    for k in range(9):
        x = x0 + (x1 - x0) * k / 8

        while p[i + 1][0] < x and i < len(p) - 2:
            i += 1

        while q[j + 1][0] < x and j < len(q) - 2:
            j += 1

        d = between(p[i], p[i + 1], x) - between(q[j], q[j + 1], x)

        if abs(d) > 2:
            n += side * d < 0
            side = d

    return n


def between(a, b, x):
    return a[1] + (b[1] - a[1]) * min(1, max(0, (x - a[0]) / (b[0] - a[0] or 1)))


def align(nodes, wires):
    ids = {n["id"]: n for n in nodes}
    cols = columns(nodes, wires)
    where = {i: c for c, members in enumerate(cols) for i in members}
    left, x = [], EDGE

    for members in cols:
        left.append(x)
        x += max(ids[i]["b"][2] for i in members) + WIDE

    ends = [
        (
            w[0],
            port(ids[w[0]], "out", w[1]) - ids[w[0]]["b"][1],
            w[2],
            port(ids[w[2]], "in", w[3]) - ids[w[2]]["b"][1],
        )
        for w in wires
    ]

    def feeds(i):  # the order in a column: the order of the inputs they go to
        return min(((where[b], tb) for a, _, b, tb in ends if a == i), default=(0, 0))

    height = {i: n["b"][3] for i, n in ids.items()}

    def stack(members, gap, y):
        out = {}

        for i in members:
            out[i], y = y, y + height[i] + gap

        return out

    def cost(tops):
        total, lines = 0, []

        for a, ta, b, tb in ends:
            if a in tops and b in tops:
                p, q = (
                    (left[where[a]] + ids[a]["b"][2], tops[a] + ta),
                    (left[where[b]], tops[b] + tb),
                )
                dy = abs(p[1] - q[1])
                total += dy + dy * dy / 60
                lines.append((a, b, list(path(p, q))))

        for a, b, line in lines:
            for i, y in tops.items():
                if i not in (a, b):
                    x0, x1, y1 = (
                        left[where[i]] - 8,
                        left[where[i]] + ids[i]["b"][2] + 8,
                        y + height[i] + 8,
                    )
                    hits = sum(x0 < px < x1 and y - 8 < py < y1 for px, py in line)
                    total += (2000 + 400 * hits) * (hits > 0)

        for (a, b, p), (c, d, q) in itertools.combinations(
            lines, 2
        ):  # wires that cross, worse between the same two columns
            total += (3000 if b == d and where[a] == where[c] else 250) * crossings(p, q)

        total += 0.3 * (max(tops[i] + height[i] for i in tops) - min(tops.values()))

        return total

    def options(c):
        members = cols[c]
        rows = (
            [list(r) for r in itertools.permutations(members)]
            if len(members) < 4
            else [sorted(members, key=feeds)]
        )
        first, then = (
            [k for k in members if ids[k]["nm"].startswith(s)]
            for s in ("Sheets", ("Geometry", "Merge"))
        )

        if first and then:  # as in every example: sheets above parts
            rows = [r for r in rows if r.index(first[0]) < min(r.index(k) for k in then)] or [
                members
            ]

        gaps = (
            range(GAP, 200, 4)
            if len(members) > 1 and all(ids[i]["k"] in FREE for i in members)
            else [GAP]
        )

        return [(r, g) for r in rows for g in gaps]

    def search(order):  # column by column, then twice more with all others in place
        tops = {}

        for c in [*order] * 3:
            rest = {i: y for i, y in tops.items() if where[i] != c}

            if not rest:
                tops = stack(cols[c], GAP, 0)
                continue

            best = None

            for r, g in options(c):
                tall = sum(height[i] for i in r) + g * (len(r) - 1)
                y0, y1 = min(rest.values()) - tall, max(rest[i] + height[i] for i in rest)
                at = stack(
                    r, g, 0
                )  # heights to try: steps, and those that make one of the wires level
                tries = (
                    {*range(int(y0), int(y1), 16)}
                    | {
                        (rest[b] + tb) - (at[a] + ta)
                        for a, ta, b, tb in ends
                        if a in at and b in rest
                    }
                    | {
                        (rest[a] + ta) - (at[b] + tb)
                        for a, ta, b, tb in ends
                        if b in at and a in rest
                    }
                )

                for y in tries:
                    v = cost(rest | stack(r, g, y)) + 0.2 * (g - GAP)

                    if best is None or v < best[0] - 1e-6:
                        best = (v, r, g, y)

            tops = rest | stack(*best[1:])

        return best[0] if len(cols) > 1 else 0, tops

    orders = (
        itertools.permutations(range(len(cols)))
        if len(cols) < 5 and len(nodes) > 4
        else [range(len(cols)), range(len(cols))[::-1]]
    )
    _, tops = min((search(o) for o in orders), key=lambda s: s[0])
    top = min(tops.values())

    for i, n in ids.items():
        move(n, left[where[i]] - n["b"][0], EDGE + tops[i] - top - n["b"][1])

    return nodes


def move(n, dx, dy):
    def r(v):
        return round(v, 1)

    n["b"] = [r(n["b"][0] + dx), r(n["b"][1] + dy), *n["b"][2:]]

    for p in [*n.get("in", []), *n.get("out", [])] if n["k"] == "comp" else []:
        p["y"] = r(p["y"] + dy)

    for key in ("low", "py"):
        if key in n:
            n[key] = r(n[key] + dy)

    if "bar" in n:
        n["bar"] = r(n["bar"] + dx)

    if "track" in n:
        n["track"] = [r(v + dx) for v in n["track"]]


def through(nodes, wires):
    """Wires that run through a component they do not belong to."""
    ids, bad = {n["id"]: n for n in nodes}, []

    for w in wires:
        a, b = ids[w[0]], ids[w[2]]
        line = list(
            path((a["b"][0] + a["b"][2], port(a, "out", w[1])), (b["b"][0], port(b, "in", w[3])))
        )
        bad += [
            (w[0], w[2], n["nm"])
            for i, n in ids.items()
            if i not in (w[0], w[2])
            and any(
                n["b"][0] - 2 < x < n["b"][0] + n["b"][2] + 2
                and n["b"][1] - 2 < y < n["b"][1] + n["b"][3] + 2
                for x, y in line
            )
        ]

    return bad


def save(path_, data):
    text = json.dumps(data, separators=(",", ":"), ensure_ascii=False)
    open(path_, "w", encoding="utf-8").write(text)

    return hashlib.sha1(text.encode()).hexdigest()[:8]


if __name__ == "__main__":
    docs = os.path.join(
        os.path.dirname(
            os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
        ),
        "docs",
    )
    out = os.path.join(docs, "assets", "players")

    for f in sorted(glob.glob(os.path.join(out, (sys.argv[1] if sys.argv[1:] else "*") + ".json"))):
        name = os.path.basename(f)[:-5]

        if name.endswith(("_gh1", "_gh2")):
            continue

        data = json.load(open(f, encoding="utf-8"))

        if "nodes" not in data:
            continue

        assert not data.get("groups"), f"{name}: groups do not move along"
        two = os.path.join(out, name + "_gh2.json")

        if os.path.exists(two):
            second = json.load(open(two, encoding="utf-8"))
            align(second["nodes"], second["wires"])
            data["gh2"] = f"{name}_gh2.json?{save(two, second)}"
            print(name, 2, through(second["nodes"], second["wires"]) or "")

        align(data["nodes"], data["wires"])
        print(name, 1, through(data["nodes"], data["wires"]) or "")
        mark, page = save(f, data), os.path.join(docs, "_figures", f"player_{name}.html")
        text = open(page, encoding="utf-8").read()
        open(page, "w", encoding="utf-8").write(
            re.sub(rf'data-player="{name}\.json\?\w+"', f'data-player="{name}.json?{mark}"', text)
        )
