"""Session files (.pb): the format of session_py, session_rust, laika_cpp and their viewer.

Closed polylines are outlines,
those under a tree group named `sheets` are the sheets, all others are parts, a polyline inside another one is its
hole. Transforms are applied and z is dropped. A result has one group per sheet in use, `sheet 1`, `sheet 2`, ...,
with the outline `sheet`, the areas `keep-out` and the parts `<name> #<copy>`, copies counted from 0.
Marks and labels are polylines `<name> #<copy> mark` and `<name> #<copy> label`. With shared edges cut once there is also a group `cut lines 1`, ... per sheet with the lines to cut, in cutting order.

For the eye, a result also has filled faces as meshes, `sheet face` and `<name> #<copy> face`: sheets light, parts black with
their holes open. They lie just below the outlines, which stay at z = 0 and are light, as names and marks are. Readers skip them.
A layout with very many points has no faces, so that the file stays small enough to be read again.

A component named `opennest` holds JSON. The service reads `spacing`, `margin` and `rotations` and ignores the rest:

    units       unit of the coordinates, millimetres if missing
    parts       [{"guid" or "name", "copies", "rotations", "turn"}] for polylines that are parts
    placements  [{"guid", "part", "copy", "sheet", "x", "y", "angle"}] for the outlines of a result, numbers from 0,
                degrees, relative to the lower left corner of the sheet
"""

import itertools
import json
import math
import re
import uuid
from pathlib import Path
from typing import Any

import shapely
from google.protobuf.message import DecodeError
from shapely.geometry import Polygon

from .cutting import CutLines
from .drawing import Curve
from .drawing import Drawing
from .job import MM_PER_UNIT
from .job import Job
from .job import JobError
from .job import Placed
from .job import Ring
from .job import move
from .labels import Labels
from .proto import opennest_session_pb2 as pb

# of a result, `cut lines 1` for `sheet 1`: the same lines as the parts, so they are not read
Matrix = tuple[float, ...]  # 4 x 4, column by column
IDENTITY: Matrix = (1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1)
KNOWN_VERSION = 1
CUT_GROUP = "cut lines"
GEOMETRY = (
    "points",
    "lines",
    "planes",
    "bboxes",
    "pointclouds",
    "meshes",
    "nurbscurves",
    "nurbssurfaces",
    "breps",
    "elements",
    "sheets",
    "instances",
)
BLACK, EDGE, SHEET, SHEET_EDGE, WHITE = (
    0.01,
    0.93,
    0.965,
    0.72,
    1.0,
)  # grey values, as in the picture
# Edges are 2.5 wide because the viewer draws its own dark, thin line around every face, which would
# cover a thinner one.
MAX_FACE_POINTS = 100_000  # in all faces together


def _multiply(a: Matrix, b: Matrix) -> Matrix:
    return tuple(
        sum(a[k * 4 + r] * b[c * 4 + k] for k in range(4)) for c in range(4) for r in range(4)
    )


def _tree(tree: Any) -> list[tuple[str, str, int]]:
    """(guid, name, index of the parent) of all nodes, parents first, from the nested or the flat form."""

    if len(tree.nodes):
        nodes = [(n.guid, n.name, n.parent_index if i else -1) for i, n in enumerate(tree.nodes)]

        if any(parent >= i for i, (_, _, parent) in enumerate(nodes)):
            raise JobError(
                "The tree in the session file is damaged: a node comes before its parent."
            )

        return nodes

    nodes = []
    stack = [(tree.root, -1)] if tree.HasField("root") else []

    while stack:
        node, parent = stack.pop()
        nodes.append((node.guid, node.name, parent))
        index = len(nodes) - 1
        stack += [(child, index) for child in reversed(node.children)]

    return nodes


def read_session(path: Path) -> Drawing:
    session = pb.Session()

    try:
        session.ParseFromString(path.read_bytes())
    except (DecodeError, OSError) as error:
        raise JobError(f"{path.name} is not a session file: {error}") from error

    if not session.HasField("objects") or not (
        session.objects.polylines or any(getattr(session.objects, g) for g in GEOMETRY)
    ):
        raise JobError(f"{path.name} is not a session file, or it has no objects.")

    objects = session.objects
    drawing = Drawing([], "mm", open_is_problem=False)

    if session.version > KNOWN_VERSION:
        drawing.notes.append(
            f"The session file has version {session.version}, newer than this reader ({KNOWN_VERSION}). Check the parts."
        )

    for group in GEOMETRY:
        count = len(getattr(objects, group)) - (_own_faces(objects) if group == "meshes" else 0)

        if count:
            drawing.ignored[
                {"sheets": "drawing sheets", "bboxes": "bounding boxes"}.get(group, group)
            ] += count

    settings = _settings(objects, drawing)
    by_guid = {p.guid: p for p in objects.polylines}
    local = {e.guid: tuple(e.xform.matrix) for e in session.xforms if len(e.xform.matrix) == 16}
    nodes = _tree(session.tree) if session.HasField("tree") else []
    results = _result_groups(nodes, by_guid)

    known: dict[str, dict[str, Any]] = {}

    for item in settings.get("parts", []) if isinstance(settings.get("parts"), list) else []:
        if isinstance(item, dict):
            known.update({str(item[k]): item for k in ("guid", "name") if item.get(k)})

    seen = set()
    world: list[Matrix] = []
    in_sheets: list[bool] = []
    group_name: list[str] = []
    group_index: list[int] = []

    for i, (guid, name, parent) in enumerate(nodes):
        matrix = local.get(guid) or local.get(name) or IDENTITY
        world.append(_multiply(world[parent], matrix) if parent >= 0 else matrix)
        polyline = by_guid.get(name)

        if polyline is None:
            in_sheets.append(
                (parent >= 0 and in_sheets[parent]) or name.lower() in ("sheets", "sheet")
            )
            group_name.append(name if parent >= 0 else "")
            group_index.append(i)
            continue

        in_sheets.append(in_sheets[parent] if parent >= 0 else False)
        group_name.append(group_name[parent] if parent >= 0 else "")
        group_index.append(group_index[parent] if parent >= 0 else -1)
        seen.add(name)

        if re.fullmatch(CUT_GROUP + r" \d+", group_name[i]):
            drawing.ignored["cutting lines (the parts are in the file as well)"] += 1
            continue

        in_result = group_index[i] in results
        is_sheet = in_sheets[i] or (in_result and polyline.name in ("sheet", "keep-out"))
        is_text = in_result and re.search(r" #\d+ label$", polyline.name) is not None
        _add(drawing, polyline, world[i], group_name[i], is_sheet, known, is_text)

    for polyline in objects.polylines:
        if polyline.guid not in seen:
            _add(drawing, polyline, local.get(polyline.guid, IDENTITY), "", False, known)

    return drawing


def _own_faces(objects: Any) -> int:
    """The fills of our own results. They show nothing that the outlines do not, so nobody has to hear of them."""

    if not any(c.type_name == "opennest" for c in objects.components):
        return 0

    names = []

    for data in objects.meshes:
        try:
            names.append(pb.Mesh.FromString(data).name)
        except DecodeError:
            continue

    return sum(
        re.fullmatch(r"sheet face|.* #\d+ face", name, re.DOTALL) is not None for name in names
    )


def _result_groups(nodes: list[tuple[str, str, int]], by_guid: dict[str, Any]) -> set[int]:
    """Groups `sheet 1`, `sheet 2`, ... of a result, recognised by the polyline `sheet` in them."""
    groups = {i for i, (_, name, _) in enumerate(nodes) if re.fullmatch(r"sheet \d+", name)}

    return {
        parent
        for _, name, parent in nodes
        if parent in groups and name in by_guid and by_guid[name].name == "sheet"
    }


def _settings(objects: Any, drawing: Drawing) -> dict[str, Any]:
    for component in objects.components:
        if "opennest" not in (component.type_name.lower(), component.name.lower()):
            drawing.ignored["components"] += 1
            continue

        try:
            data = json.loads(component.json_data)
        except ValueError:
            data = None

        if not isinstance(data, dict):
            drawing.notes.append(
                "The settings in the session file are not a JSON object and are ignored."
            )
            continue

        if data.get("units") in MM_PER_UNIT:
            drawing.units = data["units"]

        for theirs, ours in (
            ("spacing", "spacing"),
            ("margin", "sheet_margin"),
            ("rotations", "rotations"),
        ):
            value = data.get(theirs)

            if (
                isinstance(value, int | float)
                and not isinstance(value, bool)
                and math.isfinite(value)
                and value >= 0
            ):
                drawing.settings[ours] = float(value)

        return data

    return {}


def _add(
    drawing: Drawing,
    polyline: Any,
    m: Matrix,
    group: str,
    is_sheet: bool,
    known: dict[str, dict[str, Any]],
    is_text: bool = False,
) -> None:
    if polyline.HasField("is_visible") and not polyline.is_visible:
        drawing.ignored["hidden polylines"] += 1
        return

    c = polyline.coords
    points = [
        (
            m[0] * c[k] + m[4] * c[k + 1] + m[8] * c[k + 2] + m[12],
            m[1] * c[k] + m[5] * c[k + 1] + m[9] * c[k + 2] + m[13],
        )
        for k in range(0, len(c) - 2, 3)
    ]

    if len(points) < 2:
        drawing.ignored["empty polylines"] += 1
        return

    item = known.get(polyline.guid) or known.get(polyline.name) or {}

    def number(key: str, default: int) -> int:
        value = item.get(key)
        return int(value) if isinstance(value, int | float) and 0 <= value <= 3600 else default

    size = max(max(p[k] for p in points) - min(p[k] for p in points) for k in (0, 1))
    closed = len(points) > 3 and math.dist(points[0], points[-1]) <= 1e-6 * max(1.0, size)
    turn = item.get("turn")
    turn = float(turn) if isinstance(turn, int | float) and abs(turn) <= 360 else 0.0
    drawing.curves.append(
        Curve(
            points,
            closed,
            group,
            polyline.name,
            is_sheet,
            max(1, number("copies", 1)),
            number("rotations", 0),
            turn=turn,
            is_text=is_text,
        )
    )


# ---------------------------------------------------------------------------------------------------- writing


def _triangles(outline: Ring, holes: list[Ring]) -> list[Ring]:
    """The area as triangles, counter-clockwise. Empty if the outline is too broken for it; the curves are in the file anyway."""

    try:
        found = shapely.constrained_delaunay_triangles(Polygon(outline, holes))
    except shapely.GEOSException:
        return []

    return [list(shapely.geometry.polygon.orient(t).exterior.coords)[:3] for t in found.geoms]


def has_faces(job: Job, placed: list[Placed]) -> bool:
    return (
        sum(len(r) for p in placed for r in [job.parts[p.part].outline, *job.parts[p.part].holes])
        <= MAX_FACE_POINTS
    )


def layout_bytes(
    job: Job,
    placed: list[Placed],
    offsets: dict[int, tuple[float, float]],
    name: str,
    cut: CutLines | None = None,
    labels: Labels | None = None,
) -> bytes:
    """A layout as a session file. `offsets` has the position of every sheet in use."""
    session = pb.Session(name=name, guid=str(uuid.uuid4()))
    session.objects.name, session.objects.guid = "objects", str(uuid.uuid4())
    session.tree.name, session.tree.guid = "tree", str(uuid.uuid4())
    root = session.tree.root
    root.name, root.guid = name, str(uuid.uuid4())

    def group(title: str) -> Any:
        return root.children.add(name=title, guid=str(uuid.uuid4()), parent_guid=root.guid)

    def color(grey: float) -> Any:
        return pb.Color(guid=str(uuid.uuid4()), name="color", r=grey, g=grey, b=grey, a=1.0)

    def polyline(
        ring: Ring, title: str, width: float, parent: Any, grey: float, closed: bool = True
    ) -> str:
        guid = str(uuid.uuid4())
        coords = [v for x, y in (ring + ring[:1] if closed else ring) for v in (x, y, 0.0)]
        session.objects.polylines.add(
            guid=guid, name=title, coords=coords, width=width, linecolor=color(grey)
        )
        parent.children.add(name=guid, guid=str(uuid.uuid4()), parent_guid=parent.guid)

        return guid

    def face(triangles: list[Ring], title: str, z: float, parent: Any, grey: float) -> None:
        if not triangles or not filled:
            return

        mesh = pb.Mesh(guid=str(uuid.uuid4()), name=title, objectcolor=color(grey))
        keys: dict[tuple[float, float], int] = {}

        for i, triangle in enumerate(triangles):
            mesh.faces[i].vertices.extend([keys.setdefault(point, len(keys)) for point in triangle])

        for (x, y), key in keys.items():
            vertex = mesh.vertices[key]
            vertex.x, vertex.y, vertex.z = x, y, z

        session.objects.meshes.append(mesh.SerializeToString())
        parent.children.add(name=mesh.guid, guid=str(uuid.uuid4()), parent_guid=parent.guid)

    filled = has_faces(job, placed)
    below = (
        max((max(job.sheets[s].size) for s in offsets), default=0.0) / 1000
    )  # one step down, so that the outlines stay visible
    areas = (
        {k: _triangles(job.parts[k].outline, job.parts[k].holes) for k in {p.part for p in placed}}
        if filled
        else {}
    )
    strokes = {
        (label.part, label.copy): label.strokes for label in (labels.shown if labels else [])
    }
    records = []

    for number, sheet in enumerate(sorted(offsets), 1):
        dx, dy = offsets[sheet]
        node = group(f"sheet {number}")
        polyline(
            [(x + dx, y + dy) for x, y in job.sheets[sheet].outline], "sheet", 2.0, node, SHEET_EDGE
        )
        area = _triangles(job.sheets[sheet].outline, job.sheets[sheet].holes)
        face(
            [[(x + dx, y + dy) for x, y in t] for t in area], "sheet face", -2 * below, node, SHEET
        )

        for hole in job.sheets[sheet].holes:
            polyline([(x + dx, y + dy) for x, y in hole], "keep-out", 1.5, node, SHEET_EDGE)

        for p in placed:
            if p.sheet != sheet:
                continue

            part, title = job.parts[p.part], f"{job.parts[p.part].name} #{p.copy}"
            guid = polyline(move(part.outline, p, dx, dy), title, 2.5, node, EDGE)
            face(
                [move(t, p, dx, dy) for t in areas.get(p.part, [])],
                f"{title} face",
                -below,
                node,
                BLACK,
            )

            for hole in part.holes:
                polyline(move(hole, p, dx, dy), f"{title} hole", 2.5, node, EDGE)

            for mark in part.marks:
                polyline(move(mark, p, dx, dy), f"{title} mark", 1.3, node, WHITE, closed=False)

            for stroke in strokes.get((p.part, p.copy), []):
                # a closed one, as O or 8, goes in three pieces: a closed polyline inside a part is
                # a hole for other programs
                size, n = max(math.dist(stroke[0], q) for q in stroke), len(stroke)
                cuts = (
                    [0, n // 3, 2 * n // 3, n - 1]
                    if n > 3 and math.dist(stroke[0], stroke[-1]) <= 1e-6 * size
                    else [0, n - 1]
                )

                for a, b in itertools.pairwise(cuts):
                    polyline(
                        [(x + dx, y + dy) for x, y in stroke[a : b + 1]],
                        f"{title} label",
                        1.6,
                        node,
                        WHITE,
                        closed=False,
                    )

            records.append(
                {
                    "guid": guid,
                    "part": p.part,
                    "copy": p.copy,
                    "sheet": p.sheet,
                    "x": p.x,
                    "y": p.y,
                    "angle": p.angle,
                }
            )

    for number, sheet in enumerate(sorted(offsets), 1):
        if cut:
            dx, dy = offsets[sheet]
            node = group(f"{CUT_GROUP} {number}")

            for i, line in enumerate(cut.lines[sheet], 1):
                polyline(
                    [(x + dx, y + dy) for x, y in line], f"cut {i}", 1.0, node, EDGE, closed=False
                )

    settings = {
        "spacing": job.spacing,
        "margin": job.sheet_margin,
        "units": job.units or "mm",
        "parts": [
            {"name": p.name, "copies": p.copies, "rotations": p.rotations, "turn": p.turn}
            for p in job.parts
        ],
        "placements": records,
    }
    session.objects.components.add(
        type_name="opennest",
        name="opennest",
        guid=str(uuid.uuid4()),
        json_data=json.dumps(settings),
    )

    return session.SerializeToString()
