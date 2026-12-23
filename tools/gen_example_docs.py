#!/usr/bin/env python3
"""Generate docs/api/{cpp,csharp}/*.md (one page per download example) + the two index pages,
from the verified example sources under examples/downloads/. Keeps the docs in lockstep with the
code that actually compiles + runs. Run from the repo root:  python tools/gen_example_docs.py
"""
import os

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# (number, slug, title, one-line description) — 01-08 mirror the compas_nest set; 10 to 13 have no Python version.
EXAMPLES = [
    ("01", "01_collision",     "Collision",            "Nest parts (one with a hole) into a sheet (with a hole) with the physics (collision) engine."),
    ("02", "02_nfp",           "NFP + GA",             "Nest parts into a sheet with the NFP + genetic-algorithm engine (handles concave parts + holes)."),
    ("03", "03_live",          "Live animation (NFP)", "Run the NFP engine on a background thread and poll the evolving best layout (progress, fitness, live poses)."),
    ("04", "04_offset",        "Clearance offset",     "Grow every part and shrink the sheet by a clearance with nfp_offset_polygon, then nest the offset geometry — works with every engine; only `nfp_nest` also has a `spacing` parameter."),
    ("05", "05_attributes",    "Attributes",           "Carry a point (a part's centroid) and read it at the placed pose: attributes move with the part."),
    ("06", "06_pack_array",    "Pack (array)",         "Lay parts out in a deterministic grid: a fixed number of columns per row (no nesting)."),
    ("07", "07_pack_distance", "Pack (distance)",      "Lay parts out in a grid, wrapping to a new row once a row reaches a maximum width."),
    ("08", "08_text",          "Text (font)",          "Render a label to single-stroke engraving polylines using the bundled OpenNest VDA font."),
    ("09", "09_multi_sheet",   "Multi-sheet",          "Spread more parts than one sheet holds over several sheets with the physics engine, compare the four `fit_mode` values and read the quality verdict."),
    ("10", "10_constructive",  "Constructive",         "Nest onto identical rectangular sheets with the constructive engine: only the angles you list, a keep-out and optional mirroring. The run stops at a time limit."),
    ("11", "11_nest_3d",       "3D nesting",           "Pack triangle meshes into a box with the 3D engine `nest_spectral` (voxel grid, 24 orientations, clearance)."),
    ("12", "12_rotation_and_order", "Rotation limits and fixed order", "Give every part its own rotation limit, then nest the same parts twice with `nfp_nest_ex`: in the order the solver prefers and in the order you supply."),
    ("13", "13_cut_lines",     "Zero distance and common cut lines", "Nest parts without a gap, then turn them into cutting lines with `on_cut_lines`: a line that two parts share is cut only once, and nothing is cut on the edge of the sheet."),
]

# C# only, and shorter texts for the C# pages: the code says the rest.
CSHARP_ONLY = [
    ("14", "14_all_solvers", "All solvers with one class", ""),
    ("15", "15_exact_fit",   "Exact fit", ""),
    ("16", "16_offcuts",     "Offcuts, rest and report", ""),
]
CSHARP_TEXT = {
    "01_collision": "Nest with OpenNestCollision.",
    "02_nfp": "Nest with the no-fit polygon solver of OpenNest1 and OpenNest2.",
    "03_live": "Read the best layout while the solver runs on another thread, then stop it.",
    "04_offset": "A gap between parts: grow the parts and shrink the sheet before nesting.",
    "05_attributes": "Move a point, a text or a hole with its part.",
    "06_pack_array": "Parts in a grid with a fixed number of columns, without nesting.",
    "07_pack_distance": "Parts in rows of a given width, without nesting.",
    "08_text": "Text as single lines for engraving.",
    "09_multi_sheet": "Several sheets with OpenNestCollision: the four values of `fit_mode`, and the check for overlaps.",
    "10_constructive": "Nest part by part on equal rectangular sheets, only with the angles you list.",
    "11_nest_3d": "Pack meshes into a box.",
    "12_rotation_and_order": "A rotation limit per part, and the order of the parts: off, loose or strict.",
    "13_cut_lines": "Parts without a gap: a line that two parts share is cut once.",
    "14_all_solvers": "The class `Nesting`: distance, holes, rotation limits and order, the same for all three solvers. No Rhino needed.",
    "15_exact_fit": "Parts that fill a sheet exactly. `Nesting` always does this; here it is the option `exactFit` of the C function.",
    "16_offcuts": "What is left of a sheet becomes the first sheet of the next job. With a report and cut lines.",
}

# Extra sentence under the description, for pages that need one.
NOTES = {
    "09_multi_sheet": "`np_nest` returns the best layout it found, so your numbers can differ from ours between compilers. "
                      "What each mode does: [Sheets, clearance and holes](../../components/sheets_and_clearance.md#fit).",
    "10_constructive": "The engine of the component [OpenNestConstructive](../../components/opennest_constructive.md).",
    "11_nest_3d": "The Grasshopper version is [OpenNest3D](../../components/opennest3d.md).",
    "12_rotation_and_order": "What the two settings do: [Rotation limits per group](../../components/geometry_srf.md#rotation-limits-per-group) and "
                             "[Input order](../../components/sheets_and_clearance.md#input-order).",
    "13_cut_lines": "The function belongs to the shared core inside `nfp_nest`. What to know before you use it, for example about the kerf: "
                    "[Cut Lines](../../components/cut_lines.md).",
}

LANGS = {
    "cpp":    ("main.cpp",   "cpp",    "C++"),
    "csharp": ("Program.cs", "csharp", "C#"),
}

def page(num, slug, title, desc, src_rel, fence, code):
    # one project for every OS (CMake/.NET build natively); the zip carries both run scripts.
    note = f"{NOTES[slug]}\n\n" if slug in NOTES and fence != "csharp" else ""
    return (f"# {num} · {title}\n\n{desc}\n\n{note}"
            f"Project: [Download `{slug}.zip`](downloads/{slug}.zip) — Windows `run.bat`, macOS/Linux `./run.command`.\n\n"
            f"```{fence}\n{code.rstrip()}\n```\n")

def examples(lang):
    """The entries of one language, with its texts."""
    if lang != "csharp":
        return EXAMPLES
    return [(num, slug, title, CSHARP_TEXT[slug]) for num, slug, title, _ in EXAMPLES + CSHARP_ONLY]

def index(lang_dir, lang_name, blurb):
    rows = "\n".join(f"| {num} | [{title}]({slug}.md) — {desc.split('—')[0].strip().rstrip('.')} |"
                     for (num, slug, title, desc) in examples(lang_dir))
    if lang_dir == "csharp":
        rows = "\n".join(f"| {num} | [{title}]({slug}.md) | {desc} |" for num, slug, title, desc in examples(lang_dir))
        return (f"# {lang_name} Examples\n\n{blurb}\n\n| # | Example | |\n| --- | --- | --- |\n{rows}\n\n"
                "Download an example and run `run.bat` or `./run.command`: the first run builds the solvers. "
                "All functions: [C API reference](../reference.md).\n")
    return (f"# {lang_name} Examples\n\n{blurb}\n\n"
            "Each example below is a self-contained project — download it, run `run.bat` (Windows) or\n"
            "`run.command` (macOS, Linux); the first build compiles the engine it uses from source. Every function and\n"
            "parameter is listed in the [C API reference](../reference.md).\n\n"
            "| # | Example |\n| --- | --- |\n" + rows + "\n")

def main():
    for lang, (fname, fence, lang_name) in LANGS.items():
        for (num, slug, title, desc) in examples(lang):
            src = os.path.join(ROOT, "examples", "downloads", lang, slug, fname)
            with open(src, encoding="utf-8") as f:
                code = f.read()
            out = os.path.join(ROOT, "docs", "api", lang, slug + ".md")
            with open(out, "w", encoding="utf-8", newline="\n") as f:
                f.write(page(num, slug, title, desc, fname, fence, code))
    # NOTE: this file is the source of truth for docs/api/{cpp,csharp}/index.md — main() rewrites both
    # pages unconditionally, so editing the generated .md by hand is reverted by the next run
    # (docs/developing.md tells maintainers to run this script). Edit the blurbs HERE.
    engines = ("| Engine | What it does | Examples |\n| --- | --- | --- |\n"
               "| `nfp_nest` | 2D, no-fit polygon + genetic algorithm, with a rectangle fast path | 02, 03, 04, 08, 12, 13 |\n"
               "| `nest_physics` | 2D, collision / overlap relaxation | 01, 05, 09 |\n"
               "| `nest_constructive` | 2D, constructive search on identical rectangular sheets | 10 |\n"
               "| `nest_spectral` | 3D, triangle meshes into a box | 11 |\n\n"
               "06 and 07 are plain grid layouts and call no solver.\n\n")
    contract = ("You give part and sheet polygons. You get back, per part, *rotate by an angle*, *move by (tx, ty)* and\n"
                "*which sheet*. The angle is in **degrees** for `nfp_nest` and in **radians** for `np_nest` and `nc_solve`;\n"
                "sheet id `-1` means the part did not fit.")
    cpp_blurb = "Four native engines, each behind a plain **C ABI**.\n\n" + engines + contract
    cs_blurb = ("""```csharp
var nest = new Nesting { Spacing = 4 };
nest.AddSheet(new double[] { 0,0, 600,0, 600,400, 0,400 }, copies: 4);
nest.AddPart(new double[] { 0,0, 120,0, 0,90 }, copies: 30);
NestingResult result = nest.Solve(Solver.Constructive);    // or NoFitPolygon, Collision
```

Add `src/opennest_net/opennest_net.csproj` to your program and put the libraries `nfp_nest`, `nest_physics` and `nest_constructive`
next to it. In Rhino the class is in `opennest_2.gha` (namespace `OpenNestCore`). [Full example](14_all_solvers.md).

01 to 13 call the C functions directly.""")
    with open(os.path.join(ROOT, "docs", "api", "cpp", "index.md"), "w", encoding="utf-8", newline="\n") as f:
        f.write(index("cpp", "C++", cpp_blurb))
    with open(os.path.join(ROOT, "docs", "api", "csharp", "index.md"), "w", encoding="utf-8", newline="\n") as f:
        f.write(index("csharp", "C#", cs_blurb))
    print(f"wrote {sum(len(examples(lang)) for lang in LANGS)} example pages + {len(LANGS)} index pages")

if __name__ == "__main__":
    main()
