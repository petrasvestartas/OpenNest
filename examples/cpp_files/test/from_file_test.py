"""Tests from_file: python3 from_file_test.py PROGRAM. Everything is written into a temporary folder."""

import json
import math
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

PROGRAM = sys.argv[1]
DATA = Path(__file__).resolve().parent.parent / "data"
QUARTER = math.tan(math.pi / 8)  # the bulge of a quarter circle


# The search of OpenNest2 for the stool takes 0.7 seconds on a fast computer. With 1 second a slow
# one had no layout.
ENOUGH_FOR_A_LAYOUT = 10


def run(folder, file, *options, seconds=1):
    """Returns the exit code, what the program printed and the numbers of the JSON file."""
    command = [PROGRAM, str(file), "--seconds", str(seconds), "--out", folder, *options]
    result = subprocess.run(command, capture_output=True, text=True, timeout=300)
    numbers = Path(folder) / (Path(file).stem + "_nested.json")
    values = json.loads(numbers.read_text(encoding="utf-8")) if numbers.exists() else None
    numbers.unlink(missing_ok=True)

    return result.returncode, result.stdout + result.stderr, values


def nested_area(folder, name, text, *options):
    """Nests the one part of a file on a sheet of 1000 x 1000 and returns the area of the part, and the remarks."""
    file = Path(folder) / name
    file.write_text(text, encoding="utf-8")
    code, output, numbers = run(
        folder, file, "--width", "1000", "--height", "1000", "--solver", "constructive", *options
    )
    assert code == 0 and numbers["parts"] == numbers["placed"] == 1, output

    return numbers["covered"] * 1e6, numbers["remarks"]


def assert_near(value, expected):
    assert abs(value - expected) < 101, (
        value,
        expected,
    )  # the JSON file has four digits, 100 units of area


def dxf(*entities):
    pairs = (
        [(0, "SECTION"), (2, "ENTITIES")]
        + [pair for entity in entities for pair in entity]
        + [(0, "ENDSEC"), (0, "EOF")]
    )
    return "".join(f"{code}\n{value}\n" for code, value in pairs)


def line(x1, y1, x2, y2):
    return [(0, "LINE"), (8, "0"), (10, x1), (20, y1), (11, x2), (21, y2)]


def test_shipped_files(folder):
    size = ("--width", "5000", "--height", "2000")

    for name, solver, options, parts in (
        ("stool.svg", "opennest2", ("--spacing", "6"), 6),
        ("brackets.dxf", "collision", ("--spacing", "4"), 11),
        ("frames.json", "constructive", (), 22),
        ("annen_solids.obj", "opennest2", ("--spacing", "10", *size), 16),
        ("annen_plates.obj", "collision", ("--spacing", "10", *size), 16),
    ):
        code, output, numbers = run(
            folder, DATA / name, "--solver", solver, *options, seconds=ENOUGH_FOR_A_LAYOUT
        )
        assert code == 0 and numbers["passed"], output
        assert numbers["parts"] == numbers["placed"] == parts, output


def test_formats_agree(folder):
    """The same plates from every format: the same parts, the same material, no remarks but the one on slanted edges."""
    size = ("--solver", "opennest2", "--spacing", "10", "--width", "5000", "--height", "2000")

    for name in ("annen_plates.svg", "annen_plates.dxf", "annen_plates.json", "annen_solids.obj"):
        code, output, numbers = run(folder, DATA / name, *size, seconds=ENOUGH_FOR_A_LAYOUT)
        assert code == 0 and numbers["placed"] == 16 and numbers["passed"], output
        assert math.isclose(numbers["covered"] * numbers["sheets_used"], 1.41718, abs_tol=5e-5), (
            output
        )
        assert numbers["units"] == ("units" if name.endswith(".obj") else "mm"), output
        assert len(numbers["remarks"]) == name.endswith(".obj"), output


def box(x, width, depth, height, lean=0.0):
    """Eight positions and six faces, all outwards. lean: how far the upper side is moved along x."""
    corners = [
        (x + i * width + k * lean, j * depth, k * height)
        for i in (0, 1)
        for j in (0, 1)
        for k in (0, 1)
    ]

    return corners, [
        (1, 2, 4, 3),
        (5, 7, 8, 6),
        (1, 5, 6, 2),
        (3, 4, 8, 7),
        (1, 3, 7, 5),
        (2, 6, 8, 4),
    ]


def obj(*bodies, name="o"):
    lines, count = [], 0

    for corners, faces in bodies:
        lines += [f"{name} body", *(f"v {x!r} {y!r} {z!r}" for x, y, z in corners)]
        lines += ["f " + " ".join(str(count + corner) for corner in face) for face in faces]
        count += len(corners)

    return "\n".join(lines) + "\n"


def test_solids(folder):
    """A plate becomes the union of its two sides, however its faces are written."""
    corners, faces = box(0, 300, 200, 20)
    turned_over = [face[::-1] for face in faces]
    no_area = [*faces, (1, 1, 1), (1, 2, 2)]

    for text, area in (
        (obj((corners, faces)), 60000),
        (obj(box(0, 300, 200, 20, lean=30)), 330 * 200),
        (obj((corners, turned_over)), 60000),
        (obj((corners, no_area)), 60000),
        (obj((corners, faces[:-1])), 60000),  # one side is missing
        (obj(([(x + 5e6, y - 4e6, z) for x, y, z in corners], faces)), 60000),
        (obj((corners, faces)).replace("o body\n", ""), 60000),
    ):
        assert_near(nested_area(folder, "body.obj", text)[0], area)

    file = Path(folder) / "groups.obj"
    file.write_text(
        obj(box(0, 300, 200, 20), box(0, 250, 200, 20), ([(0, 0, 0)], [(1, 1, 1)]), name="g"),
        encoding="utf-8",
    )
    code, output, numbers = run(folder, file, "--width", "1000", "--height", "1000")
    assert code == 0 and numbers["parts"] == 2 and "1 objects have no flat side" in output, output


def test_units(folder):
    """The same layout in very small and very large units. Curves get as many points as before."""
    shapes = '<rect width="300" height="200"/><circle cx="500" cy="200" r="90"/>'

    for scale in (1e-4, 1e-3, 1, 1e3, 1e6):
        file = Path(folder) / "units.svg"
        file.write_text(f'<svg><g transform="scale({scale})">{shapes}</g></svg>', encoding="utf-8")
        size = (
            "--width",
            str(1000 * scale),
            "--height",
            str(1000 * scale),
            "--spacing",
            str(5 * scale),
        )
        code, output, numbers = run(folder, file, *size)
        assert code == 0 and numbers["placed"] == 2, (scale, output)
        assert math.isclose(numbers["covered"], 0.085445, abs_tol=1e-6), (scale, output)
        assert math.isclose(numbers["smallest_gap"], 5 * scale, rel_tol=1e-4), (scale, output)

    paper = '<svg width="{}" viewBox="0 0 100 50"><rect width="30" height="20"/></svg>'
    assert "0.254000 mm" in nested_area(folder, "inches.svg", paper.format("1in"))[1][0]
    assert nested_area(folder, "millimetres.svg", paper.format("100mm"))[1] == []


def test_windows_files(folder):
    """Windows line ends, and the mark at the start of a file that some editors write."""

    for name in ("stool.svg", "brackets.dxf", "frames.json"):
        file = Path(folder) / name
        file.write_bytes(
            b"\xef\xbb\xbf"
            + (DATA / name).read_bytes().replace(b"\r\n", b"\n").replace(b"\n", b"\r\n")
        )
        windows, shipped = run(folder, file)[2], run(folder, DATA / name)[2]
        assert windows["parts"] == shipped["parts"] == windows["placed"]
        assert windows["covered"] == shipped["covered"] and windows["remarks"] == shipped["remarks"]

    text = obj(box(0, 300, 200, 20)).replace("\n", "\r\n")
    assert_near(nested_area(folder, "windows.obj", text)[0], 60000)


def test_svg_shapes(folder):
    circle = math.pi * 200**2

    for shape, area in (
        ('<circle cx="300" cy="300" r="200"/>', circle),
        ('<ellipse cx="300" cy="300" rx="200" ry="100"/>', circle / 2),
        ('<path d="M100,300a200,200 0 1,0 400,0a200,200 0 1,0 -400,0z"/>', circle),
        ('<path d="M100 300A200 200 0 01500 300H100z"/>', circle / 2),
        ('<path d="M0 0L300 0 300 300 0 300Z"/>', 90000),
        ('<path d="m0 0 300 0 0 300-300 0z"/>', 90000),
        ('<path d="M0 0Q150 300 300 0z"/>', 300 * 300 / 3),
        ('<path d="M0 0C0 200 300 200 300 0z"/>', 0.6 * 300 * 200),
        (
            '<g transform="translate(9 9) rotate(30)"><rect width="300" height="200" transform="scale(2 .5)"/></g>',
            60000,
        ),
        ('<line x1="0" y1="0" x2="300" y2="0"/><polyline points="300,0 300,300 0,0"/>', 45000),
    ):
        assert_near(
            nested_area(
                folder, "shape.svg", f'<svg xmlns="http://www.w3.org/2000/svg">{shape}</svg>'
            )[0],
            area,
        )


def test_dxf_shapes(folder):
    circle = [(0, "CIRCLE"), (8, "0"), (10, 300), (20, 300), (40, 200)]
    half = [(0, "ARC"), (8, "0"), (10, 300), (20, 300), (40, 200), (50, 0), (51, 180)]
    rounded = [
        (0, "LWPOLYLINE"),
        (8, "0"),
        (70, 1),
        (10, 0),
        (20, 0),
        (10, 300),
        (20, 0),
        (42, QUARTER),
        (10, 0),
        (20, 300),
    ]
    ellipse = [
        (0, "ELLIPSE"),
        (8, "0"),
        (10, 0),
        (20, 0),
        (11, 0),
        (21, 200),
        (40, 0.5),
        (41, 0),
        (42, math.pi),
    ]
    downwards = [(230, -1)]
    half_area = math.pi * 200**2 / 2

    for entities, area in (
        ([circle], 2 * half_area),
        ([half, line(100, 300, 500, 300)], half_area),
        ([half + downwards, line(-100, 300, -500, 300)], half_area),
        ([rounded], math.pi * 300**2 / 4),
        ([rounded + downwards], math.pi * 300**2 / 4),
        ([ellipse, line(0, 200, 0, -200)], half_area / 2),
    ):
        assert_near(nested_area(folder, "shape.dxf", dxf(*entities))[0], area)


def test_nothing_is_lost_silently(folder):
    square = [
        line(0, 0, 300, 0),
        line(300, 0, 300, 300),
        line(300, 300, 0, 300),
        line(0, 300, 0, 0),
    ]
    spline = [(0, "SPLINE"), (8, "0"), (10, 0), (20, 0)]
    remarks = nested_area(folder, "extra.dxf", dxf(*square, spline, spline, line(500, 0, 600, 0)))[
        1
    ]
    assert "Not read: SPLINE, 2 times." in remarks, remarks
    assert any("open lines" in remark for remark in remarks), remarks

    twice = nested_area(folder, "twice.dxf", dxf(*square, line(0, 0, 300, 0)))
    assert_near(twice[0], 90000)
    assert "lay on others" in twice[1][0], twice

    empty = '<svg><rect width="300" height="300"/><rect x="400" width="0" height="50"/></svg>'
    assert "shapes without an area" in nested_area(folder, "empty.svg", empty)[1][-1]

    open_corner = [line(5, 0, 300, 0), *square[1:]]
    assert_near(nested_area(folder, "gap.dxf", dxf(*open_corner), "--gap", "6")[0], 90000)


def test_wrong_files(folder):
    job = '{"parts": [{"outer": [[0, 0], [9, 0], [0, 9]]}], "sheets": %s}'

    for name, text, message in (
        ("a.svg", "<svg></svg>", "no parts"),
        ("a.svg", '<svg><path d="M0 0L300 0 300 300"/></svg>', "open lines were left out"),
        ("a.svg", '<svg><path d="M0 0L300 300 300 0 0 300z"/></svg>', "cross themselves"),
        ("a.svg", '<svg><rect width="3', "middle of a tag"),
        ("a.svg", '<svg><rect width="1e400" height="1"/></svg>', "too large"),
        ("a.svg", '<svg><rect width="1e300" height="1e300"/></svg>', "larger than 1e9"),
        ("a.svg", '<svg><circle cx="5" cy="5" r="5"/></svg>', "no sheet"),
        ("a.svg", '<svg><path d="M 0 0 L 1"/></svg>', "number"),
        ("a.dxf", "AutoCAD Binary DXF\nx\n", "not a DXF file in text form"),
        ("a.dxf", dxf([(0, "LINE"), (10, "x")]), "number"),
        ("a.json", "[]", "no job"),
        ("a.json", job % '[{"outer": [[0, 0], [9, 0]]}]', "three points"),
        ("a.json", job % "[]", "no sheet"),
        ("a.json", job % '[{"outer": [[0, 0], [9, 9], [9, 0], [0, 9]]}]', "cross"),
        ("a.json", job % '[{"outer": [[0, 0], [1e-6, 0], [0, 1e-6]]}]', "smaller than 0.01"),
        (
            "a.json",
            job % '[{"outer": [[0, 0], [9, 0], [0, 9]], "holes": [[[20, 0], [21, 0], [20, 1]]]}]',
            "outside",
        ),
        ("a.obj", "v 0 0 0\nf 1 2 3\n", "position"),
        ("a.obj", "v 0 0 0\nv 0 0 0\nv 0 0 0\nf 1 2 3\n", "in one place"),
        ("a.obj", "v 0 0 0\nv 1 0 0\nf 1 2 2\n", "no parts"),
        ("a.obj", "v 0 0 nan\nf 1 1 1\n", "three numbers"),
        ("a.obj", "v 0 0 0\nf 1 1 1 1 1\n", "Triangulate"),
        ("a.stl", "solid", "no reader"),
        *(
            ("empty" + ending, "", message)
            for ending, message in (
                (".svg", "no parts"),
                (".dxf", "no drawing"),
                (".json", "unexpected end"),
                (".obj", "no faces"),
            )
        ),
    ):
        file = Path(folder) / name
        file.write_text(text, encoding="utf-8")
        code, output, numbers = run(folder, file)
        assert code == 1 and message in output and numbers is None, (name, text, code, output)


def run_test(test):
    with tempfile.TemporaryDirectory() as temporary:
        test(temporary)

    print("ok ", test.__name__, flush=True)


with ThreadPoolExecutor(3) as pool:
    list(
        pool.map(
            run_test, [test for name, test in list(globals().items()) if name.startswith("test_")]
        )
    )
