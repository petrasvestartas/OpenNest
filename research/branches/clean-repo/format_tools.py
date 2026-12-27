"""Brings the Python of tools/ (and src/api/mcp) in line with ruff.toml. Run it in OpenNest after the waiting branches and `readable` are merged:

    python format_tools.py OPENNEST RUFF

Nothing is committed. What is left is printed. A second run changes nothing.
"""
import io
import re
import subprocess
import sys
import tokenize
from pathlib import Path

root, ruff = Path(sys.argv[1]).resolve(), sys.argv[2]
NAMES = {   # one-letter names that look like 1: the new name, in the whole file
    "../src/cpp/nfp/tools/bake_engraving_font.py": {"l": "glyph"}, "bench3dm/bench.py": {"l": "heading"}, "bench3dm/multisheet_synth.py": {"l": "line"},
    "bench3dm/np_prof_report.py": {"l": "line"}, "bench3dm/np_versions.py": {"l": "record"}, "bench3dm/rhino_sampling.py": {"l": "model_layer"},
    "docs/players/align.py": {"l": "members"}, "docs/players/photos.py": {"l": "layout"}, "bench3dm/constructive.py": {"I": "Int"},
    "bench3dm/constructive_compare/drive.py": {"I": "Int"}, "bench3dm/gh_solvers.py": {"I": "Int"}, "docs/players/pack3d.py": {"I": "Int"},
}


def rename(path, names):
    text = path.read_text(encoding="utf-8")
    lines = text.splitlines(keepends=True)
    tokens = list(tokenize.generate_tokens(io.StringIO(text).readline))
    used = {t.string for t in tokens if t.type == tokenize.NAME}
    clash = [n for o, n in names.items() if o in used and n in used]
    if clash:
        sys.exit(f"{path}: the name {clash} exists already")
    for before, t in reversed(list(zip([None] + tokens, tokens))):
        if t.type == tokenize.NAME and t.string in names and not (before and before.string == "."):
            row, a, b = t.start[0] - 1, t.start[1], t.end[1]
            lines[row] = lines[row][:a] + names[t.string] + lines[row][b:]
    path.write_text("".join(lines), encoding="utf-8", newline="\n")


def run(*args):
    return subprocess.run([ruff, *args, "tools"], cwd=root, capture_output=True, text=True).stdout


for name, names in NAMES.items():
    if (root / "tools" / name).exists():
        rename(root / "tools" / name, names)
for path, old, new in (   # variables that nobody reads
    ("docs/players/examples_rhino.py", r"(?m)^    out = next\(k for k, _ in enumerate\(ex\.nodes\[5\]\.outs\).*\n", ""),
    ("web/test_figures.py", r'; x, y = dot\["x"\] \+ dot\["width"\] / 2, dot\["y"\] \+ dot\["height"\] / 2', ""),
    ("docs/players/rhino.py", "depth := ", ""),
    ("web/test_figures.py", r'(?m)^        fixed = figure\.locator.*\n', ""),
):
    p = root / "tools" / path
    p.write_text(re.sub(old, new, p.read_text(encoding="utf-8")), encoding="utf-8", newline="\n")
for _ in range(2):
    run("check", "-q", "--fix")
    run("check", "-q", "--fix", "--unsafe-fixes", "--select", "E731,F401,F841,I")
    run("format", "-q")
run("check", "-q", "--select", "E402", "--add-noqa")
run("format", "-q")
run("check", "-q", "--select", "E501", "--add-noqa")   # long texts: a line break would not make them clearer
subprocess.run([ruff, "format", "-q", "src/api/mcp"], cwd=root)
print(run("check", "--output-format", "concise"))
