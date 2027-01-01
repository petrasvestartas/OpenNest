"""Runs uv_atlas on small and on broken OBJ files and looks at what it writes. Needs only Python.

python uv_atlas_test.py <uv_atlas program>
"""

import json
import math
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

PROGRAM = str(Path(sys.argv[1]).resolve())
DATA = Path(__file__).resolve().parent.parent / "data"
SHIPPED = DATA / "annen_plates.obj"
SOLVERS = ("opennest2", "collision", "constructive")


class Obj:
    """Writes faces with their texture coordinates. Every face gets its own positions, unless told otherwise."""

    def __init__(self):
        self.lines = []
        self.positions = 0
        self.coordinates = 0

    def face(self, uv, positions=None):
        if positions is None:
            self.lines += [f"v {x} {y} {self.positions}" for x, y in uv]
            positions = range(self.positions + 1, self.positions + len(uv) + 1)
            self.positions += len(uv)

        self.lines += [f"vt {x} {y}" for x, y in uv]
        corners = [f"{p}/{self.coordinates + i + 1}" for i, p in enumerate(positions)]
        self.coordinates += len(uv)
        self.lines.append("f " + " ".join(corners))

        return list(positions)

    def rectangle(self, x, y, width, height):
        return self.face([(x, y), (x + width, y), (x + width, y + height), (x, y + height)])

    def frame(self, x, y, side, border):
        """A square with a square hole, from four polygons that meet at the corners."""
        outer = [(x, y), (x + side, y), (x + side, y + side), (x, y + side)]
        inner = [
            (x + border, y + border),
            (x + side - border, y + border),
            (x + side - border, y + side - border),
            (x + border, y + side - border),
        ]
        start = self.positions
        self.lines += [f"v {a} {b} {start}" for a, b in outer + inner]
        self.positions += 8

        for i in range(4):
            k = (i + 1) % 4
            self.face(
                [outer[i], outer[k], inner[k], inner[i]],
                [start + n + 1 for n in (i, k, 4 + k, 4 + i)],
            )


def run(folder, text, *options):
    """Exit code, all output, and the numbers from the JSON file when there is one."""
    source = Path(folder) / "model.obj"
    source.write_text(text, encoding="utf-8")
    done = subprocess.run(
        [PROGRAM, str(source), "--out", folder, *options], capture_output=True, text=True
    )
    numbers = Path(folder) / "model_packed.json"

    return (
        done.returncode,
        done.stdout + done.stderr,
        json.loads(numbers.read_text(encoding="utf-8")) if numbers.exists() else None,
    )


def packed_faces(folder):
    """The texture coordinates of every face of the written file; an empty list for a face without them."""
    coordinates = []
    faces = []

    for line in (Path(folder) / "model_packed.obj").read_text(encoding="utf-8").splitlines():
        words = line.split()

        if words and words[0] == "vt":
            coordinates.append((float(words[1]), float(words[2])))

        if words and words[0] == "f":
            corners = [w.split("/") for w in words[1:]]
            faces.append([coordinates[int(c[1]) - 1] for c in corners if len(c) > 1 and c[1]])

    return faces


def area(ring):
    return sum(a[0] * b[1] - b[0] * a[1] for a, b in zip(ring, ring[1:] + ring[:1])) / 2


def test_small_file(folder):
    """Every solver packs it, all faces have the same scale, and nothing lies outside the square."""
    obj = Obj()
    sizes = [(3, 2), (1, 4), (2, 2), (5, 1), (1, 1), (2, 3)]

    for i, (width, height) in enumerate(sizes):
        obj.rectangle(7 * i - 10, 0.5 * i, width, height)

    text = "\n".join(obj.lines)

    for solver in SOLVERS:
        code, output, numbers = run(folder, text, "--solver", solver, "--seconds", "5")
        assert code == 0, output
        assert numbers["islands"] == len(sizes) and numbers["passed"]
        assert numbers["covered_after"] > 0.5, (solver, numbers["covered_after"])
        faces = packed_faces(folder)

        for ring, (width, height) in zip(faces, sizes):
            assert math.isclose(area(ring), width * height * numbers["scale"] ** 2, rel_tol=1e-4)
            assert all(0 <= value <= 1 for point in ring for value in point)

        covered = sum(area(ring) for ring in faces)
        assert math.isclose(covered, numbers["covered_after"], rel_tol=1e-4)


def test_mirrored_island(folder):
    obj = Obj()
    obj.face([(0, 0), (0, 3), (4, 0)])  # clockwise
    obj.face([(5, 0), (9, 0), (5, 3)])
    code, output, _ = run(folder, "\n".join(obj.lines), "--seconds", "2")
    assert code == 0, output
    assert "1 islands are mirrored" in output
    mirrored, plain = packed_faces(folder)
    assert area(mirrored) < 0 < area(plain)


def test_island_with_a_hole(folder):
    """The small square has to lie in the hole: beside the frame the scale could not be above 1 / 17."""
    obj = Obj()
    obj.frame(0, 0, 10, 1)
    obj.rectangle(20, 0, 7, 7)

    for solver in SOLVERS:
        code, output, numbers = run(
            folder, "\n".join(obj.lines), "--solver", solver, "--seconds", "5"
        )
        assert code == 0, output
        assert numbers["islands"] == 2
        assert numbers["scale"] > 1 / 12, (solver, numbers["scale"])


def test_sizes_and_places(folder):
    """The layout does not depend on where the islands lie in the texture, and how large they are there."""
    sizes = [
        (0, 0, 3, 2),
        (4, 0, 1, 4),
        (6, 0, 2, 2),
        (0, 5, 5, 1),
        (0, 0, 3, 2),
    ]  # the last one lies on the first

    for scale, start in ((1, 0), (1e-6, 0), (1e5, 0), (1, 1e5)):
        obj = Obj()

        for x, y, width, height in sizes:
            obj.rectangle(start + scale * x, scale * y, scale * width, scale * height)

        code, output, numbers = run(folder, "\n".join(obj.lines), "--seconds", "2")
        assert code == 0 and numbers["islands"] == len(sizes), output
        assert numbers["covered_after"] > 0.6, output
        covered = (
            numbers["scale"] ** 2 * scale**2 * sum(width * height for _, _, width, height in sizes)
        )
        assert math.isclose(covered, numbers["covered_after"], rel_tol=1e-4), output


def test_windows_file(folder):
    obj = Obj()
    obj.rectangle(0, 0, 3, 2)
    obj.rectangle(0, 0, 1, 1)
    source = Path(folder) / "windows.obj"
    source.write_bytes(b"\xef\xbb\xbf" + "\r\n".join(obj.lines).encode())
    done = subprocess.run(
        [PROGRAM, str(source), "--seconds", "1", "--out", folder], capture_output=True, text=True
    )
    assert done.returncode == 0, done.stdout + done.stderr
    assert "islands         2" in done.stdout, done.stdout


def test_untidy_file(folder):
    obj = Obj()
    obj.lines += ["# keep this line", "usemtl first"]
    corners = obj.rectangle(0, 0, 2, 2)
    obj.face(
        [(2, 0), (4, 0), (4, 2), (2, 2)], [corners[1], 1, 1, corners[2]]
    )  # same edge, other numbers for its uv
    obj.face([(2, 0), (3, 1), (2, 2)], [corners[1], 1, corners[2]])  # a third face at that edge
    obj.rectangle(0, 0, 2, 2)  # stacked on the first, other positions
    obj.lines.append("usemtl second")
    obj.face([(6, 6), (7, 7), (8, 8)])  # no area
    obj.face([(9, 9), (9, 9), (9, 9)])  # all in one point
    obj.face([(0, 5), (2, 7), (2, 5), (0, 7)])  # crosses itself
    obj.lines += ["f 1 2 3", "f 1/1 2/2", "l 1/1 2/2", "f -1/-1 -2/-2 \\", "  -3/-3 -4/-4"]
    code, output, numbers = run(
        folder, "\n".join(obj.lines), "--solver", "constructive", "--seconds", "4"
    )
    assert code == 0, output
    assert numbers["islands"] == 5, output  # the last line repeats the crossed face

    for remark in (
        "1 faces have no texture",
        "1 faces have fewer than three",
        "3 islands have no area",
        "2 materials",
        "1 islands cover themselves",
    ):
        assert remark in output, (remark, output)

    written = (Path(folder) / "model_packed.obj").read_text(encoding="utf-8").splitlines()

    for line in ("# keep this line", "usemtl first", "usemtl second", "f 1 2 3", "f 1 2", "l 1 2"):
        assert line in written, line

    assert [w for w in written if w.startswith("v ")] == [
        w for w in obj.lines if w.startswith("v ")
    ]


def test_wrong_files(folder):
    square = "v 0 0 0\nv 1 0 0\nv 1 1 0\nvt 0 0\nvt 1 0\nvt 1 1\n"
    wrong = {
        "": "has no faces",
        "this is not a model": "has no faces",
        "v 0 0 0\nv 1 0 0\nv 1 1 0\nf 1 2 3": "no texture coordinates",
        square + "f 1/1 2/2 3/9": "texture coordinate 9",
        square + "f 1/1 2/2 7/3": "position 7",
        square + "f 1/1 2/2 0/3": "not a usable OBJ file",
        square + "vt 1e7 0\nf 1/1 2/2 3/4": "farther than 1000000",
        square + "vt 1e999 0\nf 1/1 2/2 3/4": "not a usable OBJ file",
        square + "f 1/1 2/1 3/1": "none of its faces has an area",
    }

    for text, message in wrong.items():
        code, output, numbers = run(folder, text, "--seconds", "1")
        assert code == 1 and message in output, (text, code, output)
        assert numbers is None

    for options in (["--margin", "0"], ["--solver", "best"], ["--seed"]):
        assert run(folder, square, *options)[0] == 1

    assert subprocess.run([PROGRAM, folder + "/missing.obj"], capture_output=True).returncode == 1


def test_shipped_file(folder):
    code, output, numbers = run(
        folder, SHIPPED.read_text(encoding="utf-8"), "--solver", "constructive", "--seconds", "10"
    )
    assert code == 0, output
    assert numbers["islands"] == 16
    assert numbers["covered_after"] > 0.4, output


def test_real_model(folder):
    """147 islands. Collision ends a run as soon as everything fits, so there is time for larger scales."""
    text = (DATA / "lantern.obj").read_text(encoding="utf-8")
    code, output, numbers = run(folder, text, "--solver", "collision", "--seconds", "20")
    assert code == 0, output
    assert numbers["islands"] == 147
    assert numbers["runs"] > 4, output
    assert numbers["covered_after"] > numbers["covered_before"], output


def run_test(test):
    with tempfile.TemporaryDirectory() as folder:
        test(folder)

    print("ok ", test.__name__, flush=True)


with ThreadPoolExecutor(3) as pool:
    list(
        pool.map(
            run_test, [test for name, test in list(globals().items()) if name.startswith("test_")]
        )
    )
