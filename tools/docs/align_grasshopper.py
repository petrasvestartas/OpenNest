"""Places the components of the Grasshopper example files in columns, from the wires.

align_grasshopper.py [--check] [--draw FOLDER] [file ...]       without files: all .ghx and .ghz under docs/components/files

Inputs | Sheets, Geometry, options, Run | solver | results. Every definition of a file is one band; its texts stand above it, on the
left edge of the page. Only positions and the opening view change: components, wires, values and ids stay as they are.
--check   changes nothing, names what lies outside the page or on something else
--draw    a simple picture of every file, to look at the columns without Rhino
"""

import collections
import glob
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gh2_file  # noqa: E402
import ghx_version  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
FILES = os.path.join(ROOT, "docs", "components", "files")
MARGIN, COLUMN, ROW, BAND, CLEAR = (
    40,
    80,
    20,
    60,
    8,
)  # page margin, gap between columns, in a column, between definitions and groups, beside a wire
VIEW = (1100, 620)  # canvas for which the opening view is set
NOTES = ("Scribble", "Sketch", "ScribbleObject", "SketchObject")


class Node:
    def __init__(self, ident, name, label, box):
        self.id, self.name, self.label, self.box = (
            ident,
            name,
            label,
            list(box),
        )  # box: x, y, width, height
        self.ins, self.outs, self.members, self.move = (
            [],
            [],
            None,
            (0, 0),
        )  # ports: (id, y in the box, sources)
        self.about = None  # a panel with a remark: the component on its left
        self.spot, self.shift = (
            None,
            {},
        )  # a block: its components and, for a port, how far inside its end is

    @property
    def note(self):
        return self.name in NOTES

    @property
    def gap(self):
        return ROW if self.spot is None else BAND

    @property
    def component(self):
        return self.spot is not None or len(self.ins) > 1

    @property
    def group(self):
        return self.members is not None


# ---- Grasshopper 1: XML, changed as text so that everything else stays byte for byte -------------
class One:
    def __init__(self, path):
        self.path = path

        with open(path, encoding="utf-8", newline="") as f:
            self.text = f.read()

        self.nodes, self.spots = [], {}
        starts = [m.start() for m in re.finditer(r'<chunk name="Object" index="\d+">', self.text)]
        depth_end = (
            self.text.find('<chunk name="Thumbnail"')
            if '<chunk name="Thumbnail"' in self.text
            else len(self.text)
        )

        for a, b in zip(starts, starts[1:] + [max(depth_end, starts[-1] + 1)]):
            self.read(a, b)

    def read(self, a, b):
        part = self.text[a:b]

        def value(text, name):
            return (re.search(r'<item name="%s"[^>]*>([^<]*)</item>' % name, text) or [0, ""])[1]

        box = re.compile(
            r'<item name="Bounds"[^>]*>\s*<X>([^<]*)</X>\s*<Y>([^<]*)</Y>\s*<W>([^<]*)</W>\s*<H>([^<]*)</H>'
        )
        container = part[part.index('<chunk name="Container">') :]
        name, ident = value(part, "Name"), value(container, "InstanceGuid")
        label = value(container, "Text") if name == "Scribble" else value(container, "NickName")
        first = box.search(container)
        node = Node(ident, name, label, map(float, first.groups()) if first else (0, 0, 0, 0))

        if name == "Group":
            node.members = re.findall(r'<item name="ID" index="\d+"[^>]*>([^<]*)</item>', container)

        inside = list(
            re.finditer(
                r'<chunk name="(param_input|InputParam|param_output|OutputParam)" index="\d+">',
                container,
            )
        )

        for k, m in enumerate(inside):
            text = container[
                m.start() : inside[k + 1].start() if k + 1 < len(inside) else len(container)
            ]
            _, y, _, h = map(float, box.search(text).groups())
            port = (
                value(text, "InstanceGuid"),
                y + h / 2 - node.box[1],
                re.findall(r'<item name="Source"[^>]*>([^<]*)</item>', text),
            )
            (node.ins if "nput" in m[1] else node.outs).append(port)

        if not inside and not node.group and not node.note:
            node.ins = [
                (
                    ident,
                    node.box[3] / 2,
                    re.findall(r'<item name="Source"[^>]*>([^<]*)</item>', container),
                )
            ]
            node.outs = [(ident, node.box[3] / 2, [])]

        names = "Bounds|Pivot|C[abcd]" + ("|V" if name == "Sketch" else "")
        self.spots[ident] = [
            (a + m.start(k), a + m.end(k), k - 1)
            for m in re.finditer(
                r'<item name="(?:%s)"[^>]*>\s*<X>([^<]*)</X>\s*<Y>([^<]*)</Y>' % names, part
            )
            for k in (1, 2)
        ]
        self.nodes.append(node)

    def save(self):
        edits = [(s, e, n.move[k]) for n in self.nodes for s, e, k in self.spots[n.id] if n.move[k]]
        out, at = [], 0

        for s, e, d in sorted(edits):
            out += [self.text[at:s], plain(float(self.text[s:e]) + d)]
            at = e

        text = "".join(out) + self.text[at:]
        w, h, zoom = page(self.nodes)
        view = [round((VIEW[0] - w * zoom) / 2), round((VIEW[1] - h * zoom) / 2)]
        text = re.sub(
            r'(<chunk name="Projection">.*?<X>)[^<]*(</X>\s*<Y>)[^<]*(</Y>.*?name="Zoom"[^>]*>)[^<]*',
            lambda m: f"{m[1]}{view[0]}{m[2]}{view[1]}{m[3]}{plain(zoom)}",
            text,
            count=1,
            flags=re.S,
        )

        with open(self.path, "wb") as f:
            f.write(ghx_version.stamp(text.encode("utf-8")))


def page(nodes):
    """Width and height of the page, and the zoom of the opening view"""
    w, h = (
        max(n.box[k] + n.move[k] + n.box[k + 2] for n in nodes if not n.group) + MARGIN
        for k in (0, 1)
    )

    return w, h, min(1, VIEW[0] / w, VIEW[1] / h)


def plain(v):
    return f"{v:.4f}".rstrip("0").rstrip(".") if abs(v) > 1e-9 else "0"


# ---- Grasshopper 2 -------------------------------------------------------------------------------
class Two:
    def __init__(self, path):
        self.path, self.root, self.nodes, self.chunks = path, gh2_file.load(path), [], {}

        for name, _, o in gh2_file.objects(self.root):
            ident, values = gh2_file.ids(o.get("id"))[0], o.one("CustomValues")
            text = gh2_file.custom(o, "ScribbleText")
            label = (
                values.get("Val", text[1])
                if text
                else o.get("UserName") or o.one("Nomen").get("Name")
            )
            node = Node(ident, name, label, self.box(o))

            for side, ports in (("in", node.ins), ("out", node.outs)):
                for p in gh2_file.ports(o, side):
                    b = self.box(p)
                    ports.append(
                        (
                            gh2_file.ids(p.get("id"))[0],
                            b[1] + b[3] / 2 - node.box[1],
                            gh2_file.ids(p.one("Inputs").get("Ids")),
                        )
                    )

            if not o.one("Parameters") and not node.note:
                node.ins = [(ident, node.box[3] / 2, gh2_file.ids(o.one("Inputs").get("Ids")))]
                node.outs = [(ident, node.box[3] / 2, [])]

            self.nodes.append(node)
            self.chunks[ident] = o

    @staticmethod
    def box(chunk):
        values, k = gh2_file.custom(chunk, "Attr.Bounds")
        return gh2_file.floats(values.get("Val", k))

    def save(self):
        for n in self.nodes:
            o = self.chunks[n.id]

            for c in [o] + gh2_file.ports(o, "in") + gh2_file.ports(o, "out"):
                for key in ("Attr.Bounds", "Attr.Pivot"):
                    place = gh2_file.custom(c, key)

                    if place:
                        v = gh2_file.floats(place[0].get("Val", place[1]))
                        v[0] += n.move[0]
                        v[1] += n.move[1]
                        place[0].set("Val", gh2_file.struct.pack(f"<{len(v)}f", *v), place[1])

        w, h, zoom = page(self.nodes)
        view = [
            ["ProjectionPoint", -1, -0x200, gh2_file.struct.pack("<2f", w / 2, h / 2)],
            ["ProjectionZoom", -1, 0x200, gh2_file.struct.pack("<f", max(zoom, 0.85))],
        ]  # further out the names of the inputs disappear
        self.root.items = view + [i for i in self.root.items if not i[0].startswith("Projection")]
        gh2_file.save(self.path, self.root)


def read(path):
    file = (Two if path.endswith(".ghz") else One)(path)

    for n in file.nodes:
        if n.name == "Panel" and not wired(n, file.nodes):
            left = [
                m
                for m in file.nodes
                if m.component
                and 0 < n.box[0] - m.box[0] - m.box[2] < 100
                and m.box[1] < n.box[1] + n.box[3]
                and n.box[1] < m.box[1] + m.box[3]
            ]
            n.about = min(
                left,
                key=lambda m: abs(m.box[1] + m.box[3] / 2 - n.box[1] - n.box[3] / 2),
                default=None,
            )

    return file


# ---- columns -------------------------------------------------------------------------------------
def wires(nodes):
    """[(from, y, to, y, ends)], y in the box of the component; ends: (component in the block, x) of both"""
    source = {p[0]: (n, p[1], n.shift.get(p[0], (None, n.box[2]))) for n in nodes for p in n.outs}

    return [
        (*source[s][:2], n, p[1], (source[s][2], n.shift.get(p[0], (None, 0))))
        for n in nodes
        for p in n.ins
        for s in p[2]
        if s in source
    ] + [
        (n.about, n.about.box[3] / 2, n, n.box[3] / 2, ((None, n.about.box[2]), (None, 0)))
        for n in nodes
        if n.about in nodes
    ]


def wired(n, nodes):
    own = {p[0] for p in n.outs}
    return any(p[2] for p in n.ins) or any(own & set(p[2]) for m in nodes for p in m.ins)


def bands(nodes, lines):
    """The definitions of a file: components joined by wires, from top to bottom"""
    band = {n: {n} for n in nodes}

    for a, _, b, _, _ in lines:
        if band[a] is not band[b]:
            band[a] |= band[b]

            for n in band[b]:
                band[n] = band[a]

    unique = {id(b): b for b in band.values()}.values()

    return sorted(
        ([n for n in nodes if n in b] for b in unique),
        key=lambda b: (min(n.box[1] for n in b), min(n.box[0] for n in b)),
    )


def columns(nodes, lines):
    before, after = collections.defaultdict(list), collections.defaultdict(list)

    for a, _, b, _, _ in lines:
        before[b].append(a)
        after[a].append(b)

    level = {}

    def first(n):
        if n not in level:
            level[n] = max((first(a) + 1 for a in before[n]), default=0)

        return level[n]

    for n in nodes:
        first(n)

    for n in sorted(nodes, key=lambda n: -level[n]):  # as close to the next component as possible
        if after[n]:
            level[n] = min(level[b] for b in after[n]) - 1

    return level


class Gap:
    """Room for a wire that passes a column"""

    def __init__(self):
        self.box, self.name = [0, 0, 0, 0], ""


def order(level, lines):
    """Columns from top to bottom with few crossings; long wires get a place in the columns they pass."""
    count = max(level.values()) + 1
    column = [[n for n in level if level[n] == k] for k in range(count)]
    short, passing = [], {}

    for a, ya, b, yb, _ in lines:
        at, y = a, ya

        for k in range(level[a] + 1, level[b]):
            if (a, ya, k) not in passing:  # wires from one output share the way
                passing[a, ya, k] = Gap()
                column[k].append(passing[a, ya, k])
                short.append((at, y, passing[a, ya, k], 0))

            at, y = passing[a, ya, k], 0

        short.append((at, y, b, yb))

    by = [[w for w in short if w[0] in column[k]] for k in range(count)]

    def cost():
        place = {n: k for c in column for k, n in enumerate(c)}
        total = 0

        for part in by:
            e = [((place[a], ya), (place[b], yb), b) for a, ya, b, yb in part]

            for i, p in enumerate(e):
                for q in e[:i]:
                    if (p[0] < q[0]) != (p[1] < q[1]) and p[0] != q[0] and p[1] != q[1]:
                        total += (
                            1.01 if p[2] is q[2] and p[0][0] != q[0][0] else 1
                        )  # the order of the inputs of one component counts more

        way = sum(
            abs(place[a] / len(column[k]) - place[b] / len(column[k + 1]))
            for k in range(count - 1)
            for a, _, b, _ in by[k]
        )

        return total, way

    for turn in range(
        4
    ):  # order of the inputs they go to; what only shows a result: order of the outputs
        for k in range(count - 2, -1, -1):
            place = {n: i for i, n in enumerate(column[k + 1])}
            goal = {n: [(place[b], yb) for a, _, b, yb in by[k] if a is n] for n in column[k]}
            column[k].sort(key=lambda n: (0, min(goal[n])) if goal[n] else (1, (0, 0)))

        for k in range(1, count):
            place = {n: i for i, n in enumerate(column[k - 1])}
            goal = {n: [(place[a], ya) for a, ya, b, _ in by[k - 1] if b is n] for n in column[k]}

            if turn < 3 or k == count - 1:
                column[k].sort(key=lambda n: min(goal[n]) if goal[n] else (99, 0))

    best, better = cost(), True

    while better:
        better = False

        for c in column:
            for i in range(len(c)):
                for j in range(len(c)):
                    if i == j:
                        continue

                    c.insert(j, c.pop(i))
                    now = cost()

                    if (
                        now[0] < best[0] - 1e-9
                        or abs(now[0] - best[0]) < 1e-9
                        and now[1] < best[1] - 1e-9
                    ):
                        best, better = now, True
                    else:
                        c.insert(i, c.pop(j))

    return [[n for n in c if not isinstance(n, Gap)] for c in column], best[0]


def curve(p, q, steps=16):
    """The way of a wire from p to q, as Grasshopper draws it"""
    r = max(30, abs(q[0] - p[0]) / 2)
    out = []

    for k in range(steps + 1):
        t = k / steps
        a, b, c, d = (1 - t) ** 3, 3 * (1 - t) ** 2 * t, 3 * (1 - t) * t * t, t**3
        out.append(
            (a * p[0] + b * (p[0] + r) + c * (q[0] - r) + d * q[0], (a + b) * p[1] + (c + d) * q[1])
        )

    return out


def covered(spot, lines, nodes):
    """[(wire, component that lies on it)]"""
    solid = []

    for n in nodes:
        x, y = spot[n]
        solid += [(m, x + mx, y + my) for m, (mx, my) in n.spot.items()] if n.spot else [(n, x, y)]

    out = []

    for w in lines:
        a, ya, b, yb, ((ma, xa), (mb, xb)) = w
        p, q = (spot[a][0] + xa, spot[a][1] + ya), (spot[b][0] + xb, spot[b][1] + yb)
        ends, high, low = (ma or a, mb or b), min(p[1], q[1]) - CLEAR, max(p[1], q[1]) + CLEAR
        between = [
            t
            for t in solid
            if t[0] not in ends
            and t[1] < q[0]
            and t[1] + t[0].box[2] > p[0]
            and t[2] < low
            and t[2] + t[0].box[3] > high
        ]

        if between:
            way = curve(p, q, 16 + int(abs(q[1] - p[1]) / 5))
            out += [
                (w, n)
                for n, x, y in between
                if any(
                    x - 4 < u < x + n.box[2] + 4 and y - CLEAR < v < y + n.box[3] + CLEAR
                    for u, v in way
                )
            ]

    return out


def place(nodes, lines):
    """Corner of every component of one definition, from 0, 0: {node: (x, y)}"""

    if len(nodes) == 1:
        return {nodes[0]: (0, 0)}

    column, _ = order(columns(nodes, lines), lines)
    value, spot = heights(column, lines, nodes)
    tries = 0

    while (
        covered(spot, lines, nodes) and tries < 3
    ):  # a wire still runs behind something: another order
        tries, best = tries + 1, None

        for k, c in enumerate(column):
            for i in range(len(c)):
                for j in range(len(c)):
                    if i != j and len(nodes) < 20:
                        d = c[:i] + c[i + 1 :]
                        d.insert(j, c[i])
                        now = heights(column[:k] + [d] + column[k + 1 :], lines, nodes)

                        if now[0] < (best or [value])[0] - 1e-6:
                            best = (*now, column[:k] + [d] + column[k + 1 :])

        if not best:
            break

        value, spot, column = best

    for _ in range(2):
        for c in column:
            now = level_with_ports(c, spot, lines)

            if len(covered(now, lines, nodes)) <= len(covered(spot, lines, nodes)):
                spot = now

    low = min(y for _, y in spot.values())

    return {n: (x, y - low) for n, (x, y) in spot.items()}


def level_with_ports(c, spot, lines):
    """Moves the inputs and results of a column level with the port of their wire where there is room. Those of one component stay
    together with equal gaps; components stay where they are."""
    goal = {
        n: [spot[b][1] + yb - ya for a, ya, b, yb, _ in lines if a is n]
        + [spot[a][1] + ya - yb for a, ya, b, yb, _ in lines if b is n]
        for n in c
    }
    other = {
        n: {b for a, _, b, _, _ in lines if a is n} | {a for a, _, b, _, _ in lines if b is n}
        for n in c
    }
    stacks = []  # [components, wished heights of the first one, height]

    for n in c:
        if (
            stacks
            and not n.component
            and not stacks[-1][0][-1].component
            and other[n] == other[stacks[-1][0][-1]]
        ):
            s = stacks[-1]
            s[1] += [g - s[2] for g in goal[n]]
        else:
            stacks.append([[], list(goal[n]) if not n.component else [spot[n][1]] * 1000, 0])
            s = stacks[-1]

        s[0].append(n)
        s[2] += n.box[3] + n.gap

    # heights without what stands above must not fall: the best such row, over all wished heights
    above, wish = 0, []

    for _, goals, h in stacks:
        wish.append([g - above for g in goals])
        above += h

    values = sorted({v for w in wish for v in w})
    table, back = [0] * len(values), []

    for w in wish:
        best, row, new = 0, [], []

        for i, v in enumerate(values):
            if table[i] < table[best] - 1e-9:
                best = i

            row.append(best)
            new.append(table[best] + sum(abs(v - g) for g in w))

        back.append(row)
        table = new

    i, chosen = min(range(len(values)), key=lambda i: table[i]), []

    for row in reversed(back):
        chosen.append(values[i])
        i = row[i]

    out, above = dict(spot), 0

    for (some, _, h), v in zip(stacks, reversed(chosen)):
        y = above + v

        for n in some:
            out[n] = (spot[n][0], round(y, 2))
            y += n.box[3] + n.gap

        above += h

    return out


def heights(column, lines, nodes):
    """The best height of every column: wires straight and not behind anything. (cost, {node: (x, y)})"""
    xs, x = {}, 0

    for c in column:
        width = max(n.box[2] for n in c)

        for n in c:
            xs[n] = x + (
                0 if n.component and not n.id.startswith("block") else width - n.box[2]
            )  # inputs and groups end on one line, components start on one line

        x += width + COLUMN

    height = [sum(n.box[3] + n.gap for n in c) - c[-1].gap for c in column]
    room = max(height) + 200
    level = {n: k for k, c in enumerate(column) for n in c}
    inside = {}

    for c in column:
        y = 0

        for n in c:
            inside[n] = y
            y += n.box[3] + n.gap

    def cost(start):
        spot = {n: (xs[n], start[level[n]] + inside[n]) for n in nodes}
        away = sum(min(abs(spot[a][1] + ya - spot[b][1] - yb), 400) for a, ya, b, yb, _ in lines)
        high = max(s + h for s, h in zip(start, height)) - min(start)

        return 600 * len(covered(spot, lines, nodes)) + away + 1.5 * high

    best = None

    for first in (0, 1):  # two beginnings: columns at the top, columns in the middle
        now = [round((max(height) - h) / 2) if first else 0 for h in height]
        value, better = cost(now), True

        while better:
            better = False

            for k in range(len(column)):
                straight = {
                    round(now[level[b]] + inside[b] + yb - inside[a] - ya, 2)
                    for a, ya, b, yb, _ in lines
                    if level[a] == k and level[b] != k
                }
                straight |= {
                    round(now[level[a]] + inside[a] + ya - inside[b] - yb, 2)
                    for a, ya, b, yb, _ in lines
                    if level[b] == k and level[a] != k
                }

                for s in sorted(straight | set(range(0, int(room - height[k]), 10))):
                    trial = now[:k] + [s] + now[k + 1 :]
                    c = cost(trial)

                    if c < value - 1e-6:
                        now, value, better = trial, c, True

        if best is None or value < best[0]:
            best = value, now

    low = min(best[1])

    return best[0], {n: (xs[n], best[1][level[n]] - low + inside[n]) for n in nodes}


def layout(nodes, groups):
    """Corner of every component, from 0, 0, and the size. A group is laid out for itself and then placed like one component."""
    ids = {n.id for n in nodes}
    blocks, taken = [], set()

    for g in sorted(groups, key=lambda g: -len(ids & set(g.members))):
        mine = [n for n in nodes if n.id in g.members]

        if not mine or taken & {n.id for n in mine}:
            continue

        spot, size = layout(
            mine, [h for h in groups if h is not g and set(h.members) & ids <= set(g.members)]
        )
        top = 16 + (24 if g.label else 0)
        block = Node("block " + g.id, "Block", g.label, (0, 0, size[0] + 32, size[1] + top + 16))
        block.spot = {n: (x + 16, y + top) for n, (x, y) in spot.items()}
        inner = {p[0] for n in mine for p in n.outs}
        block.ins = [
            (p[0], y + top + p[1], [s for s in p[2] if s not in inner])
            for n, (_, y) in spot.items()
            for p in n.ins
        ]
        block.outs = [(p[0], y + top + p[1], []) for n, (_, y) in spot.items() for p in n.outs]

        for n, (x, _) in spot.items():
            block.shift.update({p[0]: (n, x + 16) for p in n.ins})
            block.shift.update({p[0]: (n, x + 16 + n.box[2]) for p in n.outs})

        blocks.append(block)
        taken |= {n.id for n in mine}

    single = [n for n in nodes if n.id not in taken]
    texts = [
        n for n in single if n.note and "ko-fi" not in n.label and not n.name.startswith("Sketch")
    ]
    both = {
        n
        for n in nodes
        if not n.component and len({b for a, _, b, _, _ in wires(nodes) if a is n}) > 1
    }  # inputs of two definitions
    rest = [n for n in nodes if not n.note and n not in both]

    if (
        len(texts) > 1 and len(bands(rest, wires(rest))) == 1
    ):  # several titles in one definition: each goes above the component it stood at
        for t in texts:
            under = [
                n
                for n in single
                if n.component
                and away(n, t) < 200
                and n.box[0] < t.box[0] + t.box[2]
                and t.box[0] < n.box[0] + n.box[2]
            ]

            if under:
                n, top = min(under, key=lambda n: away(n, t)), t.box[3] + 8
                block = Node(
                    "title " + t.id, "Block", "", (0, 0, max(n.box[2], t.box[2]), n.box[3] + top)
                )
                block.spot = {t: (0, 0), n: (0, top)}
                block.ins, block.outs = (
                    [(p[0], p[1] + top, p[2]) for p in side] for side in (n.ins, n.outs)
                )
                block.shift = {
                    **{p[0]: (n, 0) for p in n.ins},
                    **{p[0]: (n, n.box[2]) for p in n.outs},
                }
                blocks.append(block)
                single = [m for m in single if m not in (n, t)]

    texts = [
        n for n in single if n.note or n.name == "Panel" and not n.about and not wired(n, nodes)
    ]
    parts = blocks + [n for n in single if n not in texts]
    lines = wires(parts)

    if cyclic(parts, lines):
        return layout(nodes, [])

    goals = {
        n: [(b, e[1][1]) for a, _, b, _, e in lines if a is n]
        for n in parts
        if not n.component and not any(p[2] for p in n.ins)
    }
    # an input for several groups, or for the middle of one
    shared = [
        n
        for n, g in goals.items()
        if g
        and all(b.spot for b, _ in g)
        and (len({b for b, _ in g}) > 1 or min(x for _, x in g) > 16)
    ]

    for n, g in goals.items():  # or one that alone joins two definitions
        rest = [m for m in parts if m not in shared and m is not n]

        if (
            n not in shared
            and len({b for b, _ in g}) > 1
            and len(bands(rest, [w for w in lines if w[0] in rest]))
            > len(bands(rest + [n], [w for w in lines if w[0] not in shared]))
        ):
            shared.append(n)

    parts, all_lines = [n for n in parts if n not in shared], lines
    lines = [w for w in lines if w[0] not in shared]
    definitions = bands(parts, lines)
    loose = [b[0] for b in definitions if len(b) == 1 and b[0].name != "Block"]

    if len(loose) < 2 and len(loose) == len(definitions):
        loose = []

    if loose:
        definitions = [b for b in definitions if b[0] not in loose]

    above = {}

    for n in (
        texts
    ):  # a text stands above the definition that it stood above; support line and logo at the top
        near = [
            (min(m.box[1] for m in b) - n.box[1], k)
            for k, b in enumerate(definitions)
            if b[0].name != "Block"
        ]
        above[n] = (
            -1
            if "ko-fi" in n.label or n.name.startswith("Sketch") or not near
            else min(near, key=lambda d: (d[0] < -60, abs(d[0])))[1]
        )

    out, spot_of, y, right = {}, {}, 0, 0

    def stack(some):
        nonlocal y, right

        for n in some:
            out[n] = (0, y)

            if n.box[2] < 6:  # an empty sketch
                out[n] = (0, 0)
                continue

            y, right = y + n.box[3] + ROW, max(right, n.box[2])

    stack(
        sorted(
            (n for n in texts if above[n] < 0),
            key=lambda n: (not n.name.startswith("Sketch"), n.box[1]),
        )
    )

    for k, b in enumerate(definitions):
        stack(n for n in texts if above[n] == k)
        inside = {id(n) for n in b}
        spot = place(b, [w for w in lines if id(w[0]) in inside])

        for n, (nx, ny) in spot.items():
            spot_of[n] = nx, y + ny

            if n.name == "Block":
                out.update({m: (nx + mx, y + ny + my) for m, (mx, my) in n.spot.items()})
            else:
                out[n] = (nx, y + ny)

            right = max(right, nx + n.box[2])

        y += max(ny + n.box[3] for n, (_, ny) in spot.items()) + (
            BAND if k + 1 < len(definitions) or loose else ROW
        )

    if loose:
        stack(loose)

    for n in shared:  # beside the components it goes to, in the room between the groups
        x = (
            min(spot_of[b][0] + e[1][1] for a, _, b, _, e in all_lines if a is n)
            - COLUMN
            - n.box[2]
        )
        solid = [(*spot_of[b], b) for b in spot_of] + [(*out[t], t) for t in texts]
        free = [
            h
            for h in range(0, int(y) + 100, 2)
            if all(
                x + n.box[2] < bx
                or bx + b.box[2] < x
                or h + n.box[3] + CLEAR < by
                or by + b.box[3] + CLEAR < h
                for bx, by, b in solid
            )
        ]
        mine = [w for w in all_lines if w[0] is n]

        def cost(h):
            spot = {**spot_of, n: (x, h)}
            return (
                len(covered(spot, mine, list(spot))),
                sum(abs(h - spot[b][1] - yb) for _, _, b, yb, _ in mine),
            )

        spot_of[n] = out[n] = (x, min(free, key=cost))
        y = max(y, out[n][1] + n.box[3] + ROW)

    return out, (right, y - ROW)


def away(n, t):
    return max(n.box[1] - t.box[1] - t.box[3], t.box[1] - n.box[1] - n.box[3])


def cyclic(nodes, lines):
    left = set(nodes)

    while left:
        free = {n for n in left if not any(b is n and a in left for a, _, b, _, _ in lines)}

        if not free:
            return True

        left -= free

    return False


def align(file):
    spot, _ = layout([n for n in file.nodes if not n.group], [n for n in file.nodes if n.group])
    low = [
        min(p[k] for p in spot.values()) for k in (0, 1)
    ]  # a group reaches a little further than its components

    for n, p in spot.items():
        n.move = tuple(
            round(p[k] - low[k] + MARGIN + (16 if low[k] else 0) - n.box[k], 4) for k in (0, 1)
        )


def faults(file, names=lambda n: f"{n.name} {n.label[:24]!r}"):
    """What lies outside the page or on something else, as texts"""
    out = []
    shown = [n for n in file.nodes if not n.group]

    def box(n):
        return (
            n.box[0] + n.move[0],
            n.box[1] + n.move[1],
            n.box[0] + n.move[0] + n.box[2],
            n.box[1] + n.move[1] + n.box[3],
        )

    for k, n in enumerate(shown):
        a = box(n)

        if a[0] < 0 or a[1] < 0:
            out.append(f"{names(n)} lies outside the page at {a[0]:.0f}, {a[1]:.0f}")

        for m in shown[:k]:
            b = box(m)

            if min(a[2], b[2]) - max(a[0], b[0]) > 1 and min(a[3], b[3]) - max(a[1], b[1]) > 1:
                out.append(f"{names(n)} lies on {names(m)}")

    parts = [n for n in shown if not n.note]

    for w, n in covered({n: box(n)[:2] for n in parts}, wires(parts), parts):
        out.append(f"the wire from {names(w[0])} to {names(w[2])} runs behind {names(n)}")

    return out


def draw(file, path):
    from PIL import Image
    from PIL import ImageDraw

    shown = [n for n in file.nodes if not n.group]

    def at(n):
        return (n.box[0] + n.move[0], n.box[1] + n.move[1])

    w, h = (int(max(at(n)[k] + n.box[k + 2] for n in shown)) + MARGIN for k in (0, 1))
    im = Image.new("RGB", (w, h), "white")
    d = ImageDraw.Draw(im)
    find = {n.id: n for n in shown}

    for g in (n for n in file.nodes if n.group):
        m = [find[i] for i in g.members if i in find]

        if m:
            box = [
                min(at(n)[0] for n in m) - 8,
                min(at(n)[1] for n in m) - 8,
                max(at(n)[0] + n.box[2] for n in m) + 8,
                max(at(n)[1] + n.box[3] for n in m) + 8,
            ]
            d.rectangle(box, fill="#eeeeee", outline="#bbbbbb")
            d.text((box[0], box[1] - 12), g.label.encode("latin-1", "replace"), fill="#888888")

    for a, ya, b, yb, _ in wires([n for n in shown if not n.note]):
        p, q = (at(a)[0] + a.box[2], at(a)[1] + ya), (at(b)[0], at(b)[1] + yb)
        d.line(curve(p, q, 40), fill="#444444", width=1)

    for n in shown:
        x, y = at(n)
        d.rectangle(
            [x, y, x + n.box[2], y + n.box[3]], outline="black", fill=None if n.note else "#d8d8d8"
        )
        d.text(
            (x + 3, y + 2),
            (n.label if n.note or not n.label else n.name[:10] + ": " + n.label)[
                : int(n.box[2] / 6) + 1
            ].encode("latin-1", "replace"),
            fill="black",
        )

    im.save(path)


def main():
    args = sys.argv[1:]
    check = "--check" in args
    folder = args[args.index("--draw") + 1] if "--draw" in args else None
    paths = [a for a in args if a.endswith((".ghx", ".ghz"))] or sorted(
        f
        for end in ("ghx", "ghz")
        for f in glob.glob(os.path.join(FILES, "**", "*." + end), recursive=True)
    )
    bad = 0

    for path in paths:
        file = read(path)

        if not check:
            align(file)

        found = faults(file)
        bad += bool(found)
        size = page(file.nodes)
        print(
            f"{os.path.relpath(path, FILES)}: {len(file.nodes)} objects, {size[0]:.0f} x {size[1]:.0f}"
        )

        for f in found:
            print("    " + f)

        if folder:
            draw(file, os.path.join(folder, os.path.basename(path).replace(".", "_") + ".png"))

        if not check and "--dry" not in args:
            file.save()

    return bad


if __name__ == "__main__":
    sys.exit(bool(main()))
