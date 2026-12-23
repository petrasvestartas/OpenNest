"""Session files (.pb): our own round trip is in test_layout.py. Here: files of others, and others reading ours."""

import json
import math
import os
import shutil
import subprocess
from pathlib import Path

import pytest

from opennest_mcp import drawing
from opennest_mcp import output
from opennest_mcp.job import Job
from opennest_mcp.job import Part
from opennest_mcp.job import Placed
from opennest_mcp.job import Sheet
from opennest_mcp.job import rectangle
from opennest_mcp.proto import opennest_session_pb2 as pb

SERVICE_EXAMPLE = Path(__file__).parents[2] / "src/opennest_service/examples/clearance_session.pb"


def layout_file(tmp_path):
    frame = Part(rectangle(40, 40), [[(10, 10), (30, 10), (30, 30), (10, 30)]], [], 1, 0, "frame")
    job = Job([Part(rectangle(20, 10), [], [[(2, 2), (8, 2)]], 2, 2, "bar"), frame], [Sheet(rectangle(200, 100), [])] * 2, 1.0, 2.0, "mm")
    placed = [Placed(0, 0, 0, 5, 5, 0), Placed(0, 1, 1, 50, 20, 180), Placed(1, 0, 1, 60, 5, 0)]
    path = tmp_path / "layout.pb"
    path.write_bytes(output.render(".pb", job, placed, "nfp"))
    return path


def closed(ring):
    return [v for x, y in [*ring, ring[0]] for v in (x, y, 0.0)]


def small_session(flat: bool) -> pb.Session:
    """A group `sheets`, a part moved and turned by two transforms, and things we do not know."""
    s = pb.Session(name="t")
    s.objects.polylines.add(guid="S", name="stock", coords=closed(rectangle(100, 50)))
    s.objects.polylines.add(guid="P", name="plate", coords=closed(rectangle(20, 10)))
    s.objects.polylines.add(guid="H", name="plate hole", coords=closed([(2, 2), (5, 2), (5, 5), (2, 5)]))
    s.objects.polylines.add(guid="O", name="open", coords=[0, 90, 0, 9, 90, 0])
    s.objects.meshes.append(b"")
    s.objects.breps.append(b"")
    s.objects.components.add(
        type_name="opennest", json_data=json.dumps({"spacing": 3, "margin": 4, "rotations": 4, "future": 1, "parts": [{"name": "plate", "copies": 5, "rotations": 2}]})
    )
    s.xforms.add(guid="g-parts").xform.matrix.extend([1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 1000, 0, 0, 1])  # by node guid: move
    for guid in ("P", "H"):
        s.xforms.add(guid=guid).xform.matrix.extend([0, 1, 0, 0, -1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1])  # by object guid: quarter turn
    if flat:
        s.version = 1
        for guid, name, parent in [("r", "root", 0), ("g-sheets", "Sheets", 0), ("n1", "S", 1), ("g-parts", "parts", 0), ("n2", "P", 3), ("n3", "H", 3), ("n4", "O", 3)]:
            s.tree.nodes.add(guid=guid, name=name, parent_index=parent)
    else:
        root = s.tree.root
        root.guid, root.name = "r", "root"
        root.children.add(guid="g-sheets", name="Sheets").children.add(guid="n1", name="S")
        parts = root.children.add(guid="g-parts", name="parts")
        for guid, name in (("n2", "P"), ("n3", "H"), ("n4", "O")):
            parts.children.add(guid=guid, name=name)
    return s


@pytest.mark.parametrize("flat", [False, True])
def test_groups_transforms_settings_and_unknown_things(tmp_path, flat):
    path = tmp_path / "a.pb"
    path.write_bytes(small_session(flat).SerializeToString() + b"\xfa\x3e\x03abc")  # an unknown field
    d = drawing.read(path)
    a = drawing.arrange(d)
    assert [s.size for s in a.sheets] == [(100, 50)]
    assert [(p.name, p.copies, p.rotations, len(p.holes)) for p in a.parts] == [("plate", 5, 2, 1)]
    assert Part(a.parts[0].outline).polygon().bounds == pytest.approx((990, 0, 1000, 20))
    assert d.settings == {"spacing": 3, "sheet_margin": 4, "rotations": 4} and d.units == "mm"
    text = " ".join(a.notes)
    assert "1 x meshes" in text and "1 x breps" in text and "open curve" in text and not a.problems


@pytest.mark.skipif(not SERVICE_EXAMPLE.exists(), reason="only in the repository")
def test_file_written_by_the_service():
    d = drawing.read(SERVICE_EXAMPLE)
    a = drawing.arrange(d)
    assert not a.problems and len(a.parts) == 23 and len(a.sheets) == 3
    assert sum(len(p.holes) for p in a.parts) == 2 and all(len(s.holes) == 1 for s in a.sheets)
    assert a.parts[0].name == "rect 200x100"


@pytest.mark.skipif(not shutil.which("protoc"), reason="needs protoc")
def test_protoc_reads_our_file(tmp_path):
    text = subprocess.run(["protoc", "--decode_raw"], input=layout_file(tmp_path).read_bytes(), capture_output=True, check=True).stdout.decode()
    assert "opennest" in text and "bar #0" in text and "sheet 1" in text


def test_session_py_reads_our_file_and_we_read_its_file(tmp_path):
    session_py = pytest.importorskip("session_py")
    session = session_py.Session.pb_load(str(layout_file(tmp_path)))
    names = sorted(p.name for p in session.objects.polylines)
    assert names == sorted(["sheet", "sheet", "bar #0", "bar #0 mark", "bar #1", "bar #1 mark", "frame #0", "frame #0 hole"])
    assert sorted(m.name for m in session.objects.meshes) == ["bar #0 face", "bar #1 face", "frame #0 face", "sheet face", "sheet face"]
    settings = next(c for c in session.objects.components if c.type_name == "opennest").extra
    assert settings["spacing"] == 1.0 and len(settings["placements"]) == 3

    s = session_py.Session("made by session_py")
    sheets, parts = s.add_group("sheets"), s.add_group("parts")

    def ring(points, name):
        polyline = session_py.Polyline([session_py.Point(x, y, 7.0) for x, y in [*points, points[0]]])
        polyline.name = name
        return polyline

    s.add_polyline(ring(rectangle(100, 50), "stock"), sheets)
    plate = ring(rectangle(20, 10), "plate")
    s.add_polyline(plate, parts)
    s.xforms[plate.guid] = (
        session_py.Xform.translation(5.0, 6.0, 7.0) @ session_py.Xform.rotation_z(math.pi / 2)
        if hasattr(session_py.Xform, "__matmul__")
        else session_py.Xform.translation(5.0, 6.0, 7.0)
    )
    s.pb_dump(str(tmp_path / "theirs.pb"))
    a = drawing.arrange(drawing.read(tmp_path / "theirs.pb"))
    assert [p.name for p in a.parts] == ["plate"] and a.sheets[0].size == pytest.approx((100, 50))
    x0, y0, _, _ = a.parts[0].polygon().bounds
    assert (x0, y0) != pytest.approx((0, 0))


@pytest.mark.skipif("OPENNEST_SERVICE_BIN" not in os.environ, reason="set OPENNEST_SERVICE_BIN to the built opennest_service")
def test_service_reads_our_file(tmp_path):
    """The service takes a drawing with a group `sheets`, which is how a job looks. Our reader and theirs must agree."""
    (tmp_path / "in.pb").write_bytes(small_session(False).SerializeToString())
    subprocess.run([os.environ["OPENNEST_SERVICE_BIN"], "--session-to-job", tmp_path / "in.pb", tmp_path / "out.json"], check=True, capture_output=True)
    job = json.loads((tmp_path / "out.json").read_text())
    ours = drawing.arrange(drawing.read(tmp_path / "in.pb"))
    assert job["spacing"] == 3 and job["margin"] == 4
    assert [p["id"] for p in job["parts"]] == ["plate"]
    theirs = [tuple(p) for p in job["parts"][0]["outer"]]
    assert [v for p in theirs for v in p] == pytest.approx([v for p in ours.parts[0].outline for v in p])
    assert len(job["parts"][0]["holes"]) == len(ours.parts[0].holes) == 1 and len(job["sheets"]) == 1


def test_turn_is_kept(tmp_path):
    session = small_session(False)
    settings = json.loads(session.objects.components[0].json_data)
    for part in settings["parts"]:
        part["turn"] = 90
    session.objects.components[0].json_data = json.dumps(settings)
    path = tmp_path / "turn.pb"
    path.write_bytes(session.SerializeToString())
    assert drawing.arrange(drawing.read(path)).parts[0].turn == 90


def test_parts_are_black_faces_with_open_holes(tmp_path):
    path = layout_file(tmp_path)
    session = pb.Session.FromString(path.read_bytes())
    faces = {}
    for data in session.objects.meshes:
        mesh = pb.Mesh.FromString(data)
        area = 0.0
        for f in mesh.faces.values():
            (ax, ay), (bx, by), (cx, cy) = [(mesh.vertices[k].x, mesh.vertices[k].y) for k in f.vertices]
            turn = (bx - ax) * (cy - ay) - (by - ay) * (cx - ax)
            assert turn > 0  # seen from above
            area += turn / 2
        x, y = [v.x for v in mesh.vertices.values()], [v.y for v in mesh.vertices.values()]
        faces.setdefault(mesh.name, []).append((area, min(x), min(y), max(x), max(y), {v.z for v in mesh.vertices.values()}, mesh.objectcolor.r))
    lines = {p.name: p for p in session.objects.polylines}
    for name, area in (("bar #0", 200), ("bar #1", 200), ("frame #0", 40 * 40 - 20 * 20)):
        ((found, *box, z, grey),) = faces[name + " face"]
        c = lines[name].coords
        assert found == pytest.approx(area) and box == pytest.approx([min(c[::3]), min(c[1::3]), max(c[::3]), max(c[1::3])])
        assert max(z) < 0 and grey < 0.05 and lines[name].linecolor.r > 0.9
    assert [f[0] for f in faces["sheet face"]] == pytest.approx([20000, 20000]) and all(f[6] > 0.9 for f in faces["sheet face"])
    assert max(z for f in faces["sheet face"] for z in f[5]) < min(faces["bar #0 face"][0][5])
    assert all(z == 0 for p in session.objects.polylines for z in p.coords[2::3])
    shown = {c.name for g in session.tree.root.children for c in g.children}
    assert {pb.Mesh.FromString(m).guid for m in session.objects.meshes} <= shown
    assert "meshes" not in " ".join(drawing.arrange(drawing.read(path)).notes)


def test_very_large_layout_has_only_outlines(tmp_path, monkeypatch):
    monkeypatch.setattr("opennest_mcp.session_file.MAX_FACE_POINTS", 10)
    path = layout_file(tmp_path)
    assert not pb.Session.FromString(path.read_bytes()).objects.meshes and len(drawing.arrange(drawing.read(path)).parts) == 3
