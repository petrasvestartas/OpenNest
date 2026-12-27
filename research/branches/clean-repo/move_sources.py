#!/usr/bin/env python3
"""Moves the sources of OpenNest into src/cpp (calculates) and src/api (calls it), and corrects every path to them.

    python move_sources.py OPENNEST              moves the files and corrects the paths, in the working tree
    python move_sources.py OPENNEST --commit     the same in two commits: the move alone, then the paths
    python move_sources.py --compas COMPAS_NEST  the matching change in compas_nest (its submodule then needs the moved OpenNest)

Can run again at any time: on a branch that has just taken over the move, it moves new files out of the old folders and corrects
new paths. Files under cloud/ and research/, RESEARCH_NOTES.md and CHANGELOG.md keep their text. At the end it lists old names that are left.
"""
import argparse
import os
import posixpath
import re
import subprocess
import sys
from pathlib import Path

# old folder or file -> new place; the first line that fits counts
MOVES = [
    ("src/opennest_cpp/src/clipper2", "src/cpp/third_party/clipper2"),
    ("src/opennest_cpp/src", "src/cpp/nfp"),
    ("src/opennest_cpp", "src/cpp/nfp"),
    ("src/opennest_core", "src/cpp/core"),
    ("src/nest_physics_cpp", "src/cpp/collision"),
    ("src/nest_constructive_cpp", "src/cpp/constructive"),
    ("src/nest_spectral_cpp/third_party", "src/cpp/third_party/pocketfft"),
    ("src/nest_spectral_cpp", "src/cpp/packing_3d"),
    ("src/opennest_job", "src/cpp/command_line"),
    ("src/opennest_2/grasshopper/EngineGate.cs", "src/api/dotnet/nest_lib/EngineGate.cs"),
    ("src/opennest_2/grasshopper", "src/api/grasshopper1/components"),
    ("src/opennest_2/nest_lib", "src/api/dotnet/nest_lib"),
    ("src/opennest_2/nest_rhino_lib", "src/api/dotnet/nest_rhino_lib"),
    ("src/opennest_2", "src/api/grasshopper1"),
    ("src/opennest_net", "src/api/dotnet/opennest_net"),
    ("src/opennest_commands", "src/api/rhino_command"),
    ("src/opennest_gh2", "src/api/grasshopper2"),
    ("src/opennest_console", "src/api/console"),
    ("src/Directory.Build.props", "src/api/Directory.Build.props"),
    ("examples/cpp_console/opennest.hpp", "src/api/cpp/opennest.hpp"),
    ("mcp", "src/api/mcp"),
]
FOLDERS = "opennest_cpp|opennest_core|nest_physics_cpp|nest_constructive_cpp|nest_spectral_cpp|opennest_job|opennest_2|opennest_net|" \
          "opennest_commands|opennest_gh2|opennest_console"
KEEP = re.compile(r"^(cloud/|CHANGELOG\.md|research/|.*RESEARCH_NOTES\.md$|.*uv\.lock$|docs/javascripts/wasm/)")
BUILT = re.compile(r"^(build\w*|bin|obj)$")

README = """# Sources

```text
cpp/                  calculates
  core/               shared geometry and the whole solve; C functions in on_core_capi.h
  nfp/                OpenNest1 and OpenNest2: no-fit polygons and a genetic algorithm (nfp_nest)
  collision/          OpenNestCollision: lets parts overlap, then moves them apart (nest_physics)
  constructive/       OpenNestConstructive: places part by part (nest_constructive)
  packing_3d/         OpenNest3D: packs meshes in a box (nest_spectral)
  command_line/       reads a job as JSON, writes the result as JSON (opennest_job)
  third_party/        Clipper2 and pocketfft, unchanged, with their licences
api/                  calls it
  cpp/                opennest.hpp, one header for C++ programs
  dotnet/             C# classes for programs and for the plug-ins (opennest_net)
  grasshopper1/       plug-in for Grasshopper 1 (opennest_2.gha)
  grasshopper2/       plug-in for Grasshopper 2, Rhino 9 (opennest_gh2.rhp)
  rhino_command/      command OpenNest in Rhino (opennest_commands.rhp)
  mcp/                server for AI assistants (opennest-mcp)
```

Build and test: [DEVELOPING.md](../DEVELOPING.md)
"""

CMAKE_HERE = "${CMAKE_CURRENT_SOURCE_DIR}"
# (new place of the file, pattern, replacement): what the general rules for paths cannot know. Applied before them.
SPECIAL = [
    # C++: Clipper2 and pocketfft have their own folder now, so it becomes an include folder
    ("src/cpp/nfp/CMakeLists.txt", r"target_include_directories\(Clipper2 PUBLIC \$\{CMAKE_CURRENT_SOURCE_DIR\}/src\)",
     f"target_include_directories(Clipper2 PUBLIC {CMAKE_HERE}/../third_party)"),
    ("src/cpp/nfp/CMakeLists.txt", r"(?<![\w/.}])src/clipper2/", "../third_party/clipper2/"),
    ("src/cpp/nfp/CMakeLists.txt", r"(?<![\w/.}])src/(?=[\w]+[./])", ""),
    ("src/cpp/nfp/CMakeLists.txt", r"(\$\{CMAKE_(?:CURRENT_)?SOURCE_DIR\})/src\b", r"\1"),
    ("src/cpp/nfp/CMakeLists.txt", r"(nfp_capi_parts PRIVATE \$\{CMAKE_SOURCE_DIR\})\)", r"\1 ${CMAKE_SOURCE_DIR}/../third_party)"),
    ("src/cpp/constructive/CMakeLists.txt", r"\$\{GEOMETRY_VENDOR\}/src/clipper2/", f"{CMAKE_HERE}/../third_party/clipper2/"),
    ("src/cpp/constructive/CMakeLists.txt", r'"\$\{GEOMETRY_VENDOR\}/src"', f'"${{GEOMETRY_VENDOR}}" "{CMAKE_HERE}/../third_party"'),
    ("src/cpp/command_line/CMakeLists.txt", r"\.\./opennest_cpp/src\)", "../third_party)"),
    ("src/cpp/command_line/CMakeLists.txt", r"\$\{NFP_DIR\}/src/", "${NFP_DIR}/"),
    ("src/cpp/command_line/CMakeLists.txt", r"\$\{CLIPPER2_ROOT\} \$\{ON_CORE_DIR\}\)", "${CLIPPER2_ROOT} ${NFP_DIR} ${ON_CORE_DIR})"),
    ("src/cpp/command_line/CMakeLists.txt", r"vendored with the NFP engine", "in third_party"),
    ("src/cpp/command_line/opennest_job.cpp", r"vendored in src/opennest_cpp/src \(margin offsets\)", "margin offsets"),
    ("src/cpp/nfp/README.md", r"`src/(capi|worker)/", r"`\1/"),
    ("DEVELOPING.md", r"`src/capi/nfp_nest_capi", "`capi/nfp_nest_capi"),
    ("src/cpp/nfp/RectPack.h", r"<rev>:src/opennest_cpp/src/RectPack\.h", "<rev>:<its path at that time>"),
    ("src/cpp/nfp/tools/version_compare.py", r"git archive TAG src/opennest_cpp src/opennest_core \|", "git archive TAG src |"),
    ("CMakeLists.txt", r"files of src/opennest_cpp\)", "files in src/cpp/third_party)"),
    ("DEVELOPING.md", r"Clipper2 in `src/opennest_cpp`", "Clipper2 in `src/cpp/third_party`"),
    # tools that join a path or count folders
    ("src/cpp/nfp/tools/*.py", r"HERE\.parents\[2\]", "HERE.parents[3]"),
    ("src/cpp/*/*/*.py", r'"opennest_core", "tests"', '"core", "tests"'),
    ("src/cpp/nfp/tools/version_compare.py", r'REPO / "src" / "opennest_job"', 'REPO / "src" / "cpp" / "command_line"'),
    ("tools/bench3dm/missed.py", r'source, clipper = HERE / "missed_fit.cpp", ROOT / "src" / "opennest_cpp" / "src"',
     'source, clipper = HERE / "missed_fit.cpp", ROOT / "src" / "cpp" / "third_party"'),
    ("tools/bench3dm/*.py", r'"src" / "opennest_cpp"', '"src" / "cpp" / "nfp"'),
    ("tools/bench3dm/*.py", r'"src" / "nest_physics_cpp"', '"src" / "cpp" / "collision"'),
    ("tools/derive_ghx.py", r'"src", "opennest_2", "grasshopper"', '"src", "api", "grasshopper1", "components"'),
    ("tools/check_docs.py", r'(?m)^for f in walk\(os\.path\.join\(ROOT, "src", "opennest_2"\), "\.cs"\):',
     'for f in walk(os.path.join(ROOT, "src", "api", "dotnet"), ".cs") + walk(os.path.join(ROOT, "src", "api", "grasshopper1"), ".cs"):'),
    ("tools/check_players.py", r"def __init__\(self, folder\):", "def __init__(self, *folders):"),
    ("tools/check_players.py", r'for d, _, files in os\.walk\(os\.path\.join\(ROOT, "src", folder\)\):',
     'for d, _, files in (found for folder in folders for found in os.walk(os.path.join(ROOT, "src", "api", folder))):'),
    ("tools/check_players.py", r'Source\("opennest_2"\), Source\("opennest_gh2"\)', 'Source("grasshopper1", "dotnet"), Source("grasshopper2")'),
    ("tools/gh2_test/Program.cs", r'Path\.Combine\(Directory\.GetCurrentDirectory\(\), "src"\)', 'Path.Combine(Directory.GetCurrentDirectory(), "src", "api")'),
    ("tools/gh2_test/Program.cs", r'Path\.Combine\(src, "opennest_2", "grasshopper"\)', 'Path.Combine(src, "grasshopper1", "components")'),
    ("tools/gh2_test/Program.cs", r'Path\.Combine\(src, "opennest_gh2"', 'Path.Combine(src, "grasshopper2"'),
    ("tools/gh2_test/Program.cs", r'Path\.Combine\(src, "opennest_2", "bin"', 'Path.Combine(src, "grasshopper1", "bin"'),
    ("tools/api_test/same_layout_test.py", r'ROOT / "mcp" / "src"', 'ROOT / "src" / "api" / "mcp" / "src"'),
    # an older version to compare with still has the old folders
    ("tools/run_tests.py", r'(?m)^(    "constructive": \("src/)nest_constructive_cpp(", .*\n\}\n)(?!OLD)',
     r'\1cpp/constructive\2OLD_FOLDERS = {"nfp": "opennest_cpp", "spectral": "nest_spectral_cpp"}   # in src, of a base version before the sources moved' "\n"),
    ("tools/run_tests.py", r"(?m)^(    source, options = ENGINES\[engine\]\n)(?!    if)",
     r"\1    if base_source and not (base_source / source).exists():" "\n        source = Path(\"src\", OLD_FOLDERS[engine])\n"),
    ("tools/bench3dm/constructive_compare/drive.py", r'\(version / "src/opennest_core/on_core_capi\.h"\)\.read_text\(\)',
     'next(p for p in (version / "src/cpp/core/on_core_capi.h", version / "src" / "opennest_core" / "on_core_capi.h") if p.exists()).read_text()'),
    ("tools/bench3dm/constructive_compare/drive.py", r'\(version / "src/nest_constructive_cpp/include/nest_constructive\.h"\)\.read_text\(\)',
     'next(p for p in (version / "src/cpp/constructive/include/nest_constructive.h", version / "src" / "nest_constructive_cpp" / "include" / "nest_constructive.h")'
     " if p.exists()).read_text()"),
    # browser build
    ("tools/web/wasm.sh", r'src="\$root/src"; nfp="\$src/opennest_cpp"', 'src="$root/src/cpp"; nfp="$src/nfp"'),
    ("tools/web/wasm.sh", r'-I"\$nfp/src" -I"\$nfp/src/capi"', '-I"$nfp" -I"$nfp/capi" -I"$src/third_party"'),
    ("tools/web/wasm.sh", r"\$nfp/src/clipper2/", "$src/third_party/clipper2/"),
    ("tools/web/wasm.sh", r"\$nfp/src/", "$nfp/"),
    ("tools/web/wasm.sh", r"\$src/opennest_core", "$src/core"),
    ("tools/web/wasm.sh", r"\$src/nest_physics_cpp", "$src/collision"),
    ("tools/web/wasm.sh", r"\$src/nest_constructive_cpp", "$src/constructive"),
    ("tools/web/wasm.sh", r"\$src/nest_spectral_cpp", "$src/packing_3d"),
    ("tools/web/*", r'#include "opennest_core/', '#include "core/'),
    ("tools/web/*", r'#include "nest_physics_cpp/', '#include "collision/'),
    ("tools/web/*", r'#include "nest_constructive_cpp/', '#include "constructive/'),
    # workflows
    (".github/workflows/examples.yml", r"(?m)^      - 'src/opennest_cpp/\*\*'\n      - 'src/opennest_core/\*\*'\n      - 'src/nest_physics_cpp/\*\*'\n",
     "      - 'src/cpp/**'\n      - 'src/api/cpp/**'\n"),
    (".github/workflows/test_package.yml", r'"opennest_cpp nfp_nest" "nest_physics_cpp nest_physics" "nest_constructive_cpp nest_constructive" '
     r'"nest_spectral_cpp nest_spectral"', '"nfp nfp_nest" "collision nest_physics" "constructive nest_constructive" "packing_3d nest_spectral"'),
    (".github/workflows/test_package.yml", r"src/\$1", "src/cpp/$1"),
    (".github/workflows/publish.yml", r"src/opennest_\{2,commands,gh2\}/", "src/api/{grasshopper1,rhino_command,grasshopper2}/"),
    (".github/workflows/mcp.yml", r"working-directory: mcp\b", "working-directory: src/api/mcp"),
    (".github/workflows/mcp.yml", r"--out-dir dist mcp\b", "--out-dir dist src/api/mcp"),
    (".github/workflows/mcp.yml", r"cd mcp && \.\./mcp-publisher", "cd src/api/mcp && ../../../mcp-publisher"),
    ("src/api/mcp/README.md", r"(?m)^cd mcp$", "cd src/api/mcp"),
    ("src/api/mcp/server.json", r'"subfolder": "mcp"', '"subfolder": "src/api/mcp"'),
    # C#: the classes are in the folder dotnet beside the plug-in, the names of the resources stay
    ("src/api/grasshopper1/opennest_2.csproj", r'    <EmbeddedResource Include="grasshopper\\OpenNest3D\.png" />',
     r'    <EmbeddedResource Include="components\\OpenNest3D.png" LogicalName="opennest_2.grasshopper.OpenNest3D.png" />{NL}'
     r'  </ItemGroup>{NL}{NL}'
     r'  <!-- The classes without a Grasshopper component. -->{NL}'
     r'  <ItemGroup>{NL}'
     r'    <Compile Include="..\\dotnet\\nest_lib\\**\\*.cs;..\\dotnet\\nest_rhino_lib\\**\\*.cs" />{NL}'
     r'    <EmbeddedResource Include="..\\dotnet\\nest_rhino_lib\\Properties\\Resources.resx" LogicalName="@RESX@" />'),
    ("src/api/console/Program.cs", r"opennest_cpp", "src/cpp/nfp"),
    ("src/api/console/Program.cs", r"\(nest_physics_cpp\)", "(src/cpp/collision)"),
    # examples to download
    ("examples/downloads/cpp/_shared/CMakeLists.txt", r'"nfp_nest_capi\.h"      nfp_nest          opennest_cpp          opennest_cpp/src\)',
     '"nfp_nest_capi.h"      nfp_nest          cpp/nfp          cpp/nfp)'),
    ("examples/downloads/cpp/_shared/CMakeLists.txt", r"nest_physics      nest_physics_cpp      nest_physics_cpp\)", "nest_physics      cpp/collision    cpp/collision)"),
    ("examples/downloads/cpp/_shared/CMakeLists.txt", r"nest_constructive nest_constructive_cpp nest_constructive_cpp/include\)",
     "nest_constructive cpp/constructive cpp/constructive/include)"),
    ("examples/downloads/cpp/_shared/CMakeLists.txt", r"nest_spectral     nest_spectral_cpp     nest_spectral_cpp\)", "nest_spectral     cpp/packing_3d   cpp/packing_3d)"),
    ("examples/downloads/csharp/_shared/run.command", r"nfp_nest:opennest_cpp nest_physics:nest_physics_cpp nest_constructive:nest_constructive_cpp nest_spectral:nest_spectral_cpp",
     "nfp_nest:cpp/nfp nest_physics:cpp/collision nest_constructive:cpp/constructive nest_spectral:cpp/packing_3d"),
    # with backslashes: `copy` of Windows takes /nfp for an option
    ("examples/downloads/csharp/_shared/run.bat", r"nfp_nest          opennest_cpp         ", r"nfp_nest          cpp\\nfp         "),
    ("examples/downloads/csharp/_shared/run.bat", r"nest_physics      nest_physics_cpp     ", r"nest_physics      cpp\\collision   "),
    ("examples/downloads/csharp/_shared/run.bat", r"nest_constructive nest_constructive_cpp", r"nest_constructive cpp\\constructive"),
    ("examples/downloads/csharp/_shared/run.bat", r"nest_spectral     nest_spectral_cpp    ", r"nest_spectral     cpp\\packing_3d  "),
    ("examples/cpp_console/CMakeLists.txt", r"(?m)^(add_executable\(nest_demo main\.cpp\)\r?\n)(?!target_include)",
     r'\1target_include_directories(nest_demo PRIVATE "${ENGINE_ROOT}/src/api/cpp")' "\n"),
    # texts
    ("DEVELOPING.md", r"`\.\./opennest_cpp/build", "`../../cpp/nfp/build"),
    ("DEVELOPING.md", r"`\.\./nest_physics_cpp/build", "`../../cpp/collision/build"),
    ("DEVELOPING.md", r"`\.\./nest_constructive_cpp/build", "`../../cpp/constructive/build"),
    ("DEVELOPING.md", r"`\.\./nest_spectral_cpp/build", "`../../cpp/packing_3d/build"),
    ("src/cpp/nfp/README.md", r"(?m)^# opennest_cpp:", "# nfp:"),
    ("src/cpp/nfp/CMakeLists.txt", r"project\(opennest_cpp ", "project(nfp "),
    ("tools/bench3dm/puzzle_jobs.py", r"of nest_constructive_cpp \(", "of OpenNestConstructive ("),
    (".agents/skills/release/SKILL.md", r"folder `mcp/`", "folder `src/api/mcp/`"),
    (".agents/skills/release/SKILL.md", r"C header of each solver in `src`", "C header of each solver in `src/cpp`"),
    ("DEVELOPING.md", r"(?m)^`mcp/` holds", "`src/api/mcp/` holds"),
    ("DEVELOPING.md", r"Only when `mcp/` has", "Only when `src/api/mcp/` has"),
    ("tools/release.py", r"all files of mcp/ and", "all files of src/api/mcp and"),
    (".github/workflows/mcp.yml", r"package in mcp/ as", "package in src/api/mcp as"),
]
COMPAS = [
    ("CMakeLists.txt", r"/src/nest_physics_cpp\"", '/src/cpp/collision"'),
    ("CMakeLists.txt", r'set\(NFP_DIR "\$\{NEST_DIR\}/src/opennest_cpp"\)', 'set(NFP_DIR "${NEST_DIR}/src/cpp/nfp")\nset(THIRD_PARTY_DIR "${NEST_DIR}/src/cpp/third_party")'),
    ("CMakeLists.txt", r"/src/nest_constructive_cpp\"", '/src/cpp/constructive"'),
    ("CMakeLists.txt", r"/src/opennest_core\"", '/src/cpp/core"'),
    ("CMakeLists.txt", r"The engines live under src/ there", "The engines live under src/cpp there"),
    ("CMakeLists.txt", r"\$\{NFP_DIR\}/src/clipper2/", "${THIRD_PARTY_DIR}/clipper2/"),
    ("CMakeLists.txt", r'"\$\{NFP_DIR\}/src"', '"${NFP_DIR}" "${THIRD_PARTY_DIR}"'),
    ("CMakeLists.txt", r"\$\{NFP_DIR\}/src/", "${NFP_DIR}/"),
    ("pyproject.toml", r'(?m)^    "external/nest/src/nest_constructive_cpp/\*\*",\n    "external/nest/src/nest_physics_cpp/\*\*",\n'
     r'    "external/nest/src/opennest_core/\*\*",\n    "external/nest/src/opennest_cpp/src/\*\*",\n',
     "".join(f'    "external/nest/src/cpp/{f}",\n' for f in ("collision/**", "constructive/**", "core/**", "nfp/*.cpp", "nfp/*.h", "nfp/capi/**", "nfp/worker/**",
                                                                   "third_party/clipper2/**"))),
]


def git(repo, *args):
    return subprocess.run(["git", "-C", str(repo), *args], check=True, capture_output=True, text=True).stdout


def tracked(repo):
    return [n for n in git(repo, "ls-files", "-z").split("\0") if n]


def new_place(path):
    for old, new in MOVES:
        if path == old or path.startswith(old + "/"):
            return new + path[len(old):]
    return path


def old_places(path):
    """Where a file may have been before; more than one for src/cpp/nfp."""
    return [old + path[len(new):] for old, new in MOVES if path == new or path.startswith(new + "/")] or [path]


def move(repo):
    names, moved = set(tracked(repo)), 0
    for name in sorted(names):
        target = new_place(name)
        if target == name:
            continue
        if target in names:
            print(f"BOTH    {name} and {target} exist: bring the changes together by hand and delete the old one")
            continue
        (repo / target).parent.mkdir(parents=True, exist_ok=True)
        git(repo, "mv", name, target)
        moved += 1
    # empty folders of the old tree; folders with built files stay, git ignores them
    for old, _ in MOVES:
        for folder, _, _ in os.walk(repo / old, topdown=False):
            if not os.listdir(folder):
                os.rmdir(folder)
    print(f"{moved} files moved")


ROOT_PATH = re.compile(r"(?<![\w-])src[/\\](?:" + FOLDERS + r")(?![\w-])(?:[/\\][\w.-]+)*[/\\]?|(?<![\w-])src/Directory\.Build\.props|(?<![\w-])examples/cpp_console/opennest\.hpp")
MCP_PATH = re.compile(r"(?<![\w/.\\-])mcp/(?=(?:src|tests|desktop)\b|pyproject\.toml|server\.json|README\.md|LICENSE)")
BARE_PATH = re.compile(r"(?<![\w/\\.:-])(" + FOLDERS + r")/(?=[a-z][\w.-]*(?:/|\.(?:cs|cpp|h|hpp|py|csproj)\b))[\w./-]*\w")
RELATIVE = re.compile(r"(?<![\w./\\])(?:\.\.[/\\])+[\w.*-]+(?:[/\\][\w.*-]+)*|(?<=[)}][/\\])(?:\.\.[/\\])+[\w.*-]+(?:[/\\][\w.*-]+)*|(?<=\))(?:\.\.[/\\])+[\w.*-]+(?:[/\\][\w.*-]+)*")


def corrected(repo, name, text):
    olds, folder = [posixpath.dirname(p) for p in old_places(name)], posixpath.dirname(name)

    def mapped(token):
        slash = "\\" if "\\" in token else "/"
        path = token.replace("\\", "/")
        tail = "/" if path.endswith("/") else ""
        return (new_place(path.rstrip("/")) + tail).replace("/", slash)

    def there(path):
        parts = path.split("/")
        for i, part in enumerate(parts):
            if BUILT.match(part) or "*" in part:
                parts = parts[:i]
                break
        return bool(parts) and not parts[0].startswith("..") and (repo / "/".join(parts)).exists()

    def relative(match):
        token = match[0]
        slash = "\\" if "\\" in token else "/"
        path = token.replace("\\", "/")
        here = posixpath.normpath(posixpath.join(folder, path))
        if there(here) and new_place(here) == here:
            return token
        for old in olds:
            before = posixpath.normpath(posixpath.join(old, path))
            if not before.startswith("..") and there(new_place(before)):
                return posixpath.relpath(new_place(before), folder or ".").replace("/", slash)
        return token

    for place, pattern, replacement in SPECIAL:
        if Path(name).match(place) and name.count("/") == place.count("/"):
            newline = "\r\n" if "\r\n" in text else "\n"
            text = re.sub(pattern, replacement.replace("{NL}", newline.replace("\r", r"\r").replace("\n", r"\n")).replace(
                "@RESX@", "opennest_2.nest_rhino_lib.Properties.Resources.resources"), text)
    text = RELATIVE.sub(relative, text)
    text = ROOT_PATH.sub(lambda m: mapped(m[0]), text)
    text = MCP_PATH.sub("src/api/mcp/", text)
    if not name.startswith("examples/downloads/"):
        text = BARE_PATH.sub(lambda m: mapped("src/" + m[0]), text)
    return text


def paths(repo):
    changed = []
    for name in tracked(repo):
        file = repo / name
        if KEEP.match(name) or file.is_symlink() or not file.is_file() or file.stat().st_size > 3_000_000:
            continue
        raw = file.read_bytes()
        if b"\0" in raw:
            continue
        try:
            text = raw.decode("utf-8")
        except UnicodeDecodeError:
            continue
        after = README if name == "src/README.md" else corrected(repo, name, text)
        if after != text:
            file.write_bytes(after.encode("utf-8"))
            changed.append(name)
    print(f"{len(changed)} files with corrected paths")
    pack = next((repo / "tools").rglob("pack_examples.py"))
    if any(n.startswith("examples/downloads/") for n in changed):
        subprocess.run([sys.executable, str(pack)], cwd=repo, check=True, stdout=subprocess.DEVNULL)
        print("downloads of the examples packed again")


def left(repo):
    old = re.compile(r"\b(opennest_cpp|opennest_core|nest_[a-z]+_cpp)\b|src[/\\](" + FOLDERS + r")\b|(?<![\w./\\])(opennest_2|opennest_gh2|opennest_commands)/[a-z]")
    lines = [f"{name}:{i}: {line.strip()[:160]}" for name in tracked(repo) if not KEEP.match(name) and (repo / name).stat().st_size < 3_000_000
             for i, line in enumerate((repo / name).read_bytes().decode("utf-8", "replace").splitlines(), 1) if old.search(line)]
    print(f"{len(lines)} lines with an old name left" + "".join("\n    " + line for line in lines))


def compas(repo):
    for name, pattern, replacement in COMPAS:
        file = repo / name
        text = file.read_text(encoding="utf-8")
        after = re.sub(pattern, lambda m: replacement, text)
        if after != text:
            file.write_text(after, encoding="utf-8")
    for name in tracked(repo):
        if name == "CHANGELOG.md" or not name.endswith((".py", ".cpp", ".h", ".md", ".toml", ".yml", ".txt", ".cmake", ".pyi")):
            continue
        file = repo / name
        text = file.read_text(encoding="utf-8")
        after = ROOT_PATH.sub(lambda m: new_place(m[0].rstrip("/")) + ("/" if m[0].endswith("/") else ""), text)
        if after != text:
            file.write_text(after, encoding="utf-8")
    print(git(repo, "diff", "--stat"))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("repo", type=Path)
    ap.add_argument("--commit", action="store_true")
    ap.add_argument("--compas", action="store_true")
    a = ap.parse_args()
    repo = a.repo.resolve()
    if a.commit and git(repo, "status", "--porcelain", "-uno").strip():
        sys.exit("commit or remove your own changes first")
    if a.compas:
        return compas(repo)
    move(repo)
    if a.commit and git(repo, "diff", "--cached", "--name-only").strip():
        git(repo, "commit", "-q", "-m", "Sources in two folders: src/cpp calculates, src/api calls it. Files moved only [skip ci]")
    paths(repo)
    if a.commit and git(repo, "status", "--porcelain", "-uno").strip():
        git(repo, "commit", "-q", "-a", "-m", "Paths to the moved sources [skip ci]")
    left(repo)


if __name__ == "__main__":
    main()
