"""The interfaces of OpenNest stay in step: option names, defaults, C signatures. Reads the sources only, takes a second.

    python tools/api_test/consistency_test.py                    compare; exit code 0 = in step
    python tools/api_test/consistency_test.py --write            also write the lists below from the sources
    python tools/api_test/consistency_test.py --compas FOLDER    with a checkout of compas_nest in place of its list

api_options.py       every option in every interface, with the reason for every difference. Edit it when an option changes.
c_api.txt            the C functions and structs. New lines come from --write; a line is never changed or removed.
compas_nest_api.json parameters of the compas_nest solvers and the C fields it binds, from --write --compas FOLDER.
tools/api_test/API_CONSISTENCY.md   the table for people, from --write.

api_test.py compares the C headers with C# to the byte, with the .NET SDK. same_layout_test.py compares layouts.
"""

import argparse
import ast
import json
import re
import sys
from pathlib import Path

from api_options import INTERFACES
from api_options import NO_FIELD
from api_options import NO_OPTION
from api_options import NOT_BOUND
from api_options import OPTIONS
from api_options import RESULTS
from api_test import HERE
from api_test import ROOT
from api_test import Header

sys.path.insert(0, str(ROOT / "tools"))
from source_text import calls_on_one_line  # noqa: E402

HPP = "src/api/cpp/opennest.hpp"
NESTING = "src/api/dotnet/nest_lib/OpenNestCore/Nesting.cs"
CATALOG = "src/api/grasshopper1/components/nest_options_catalog.cs"
COMMAND = "src/api/rhino_command/OpenNestCommand.cs"
COMMAND_OPTIONS = "src/api/rhino_command/OpenNestCommandSelection.cs"
SERVER = "src/api/mcp/src/opennest_mcp/server.py"
C_LIST, COMPAS_LIST, TABLE = (
    HERE / "c_api.txt",
    HERE / "compas_nest_api.json",
    HERE / "API_CONSISTENCY.md",
)
SOLVERS = {
    "NFP": "opennest",
    "Collision": "opennest_collision",
    "Constructive": "opennest_constructive",
}
GH1, GH2 = "src/api/grasshopper1/components/", "src/api/grasshopper2/components/"
BUDGET = {
    "NFP": (GH1 + "component_nest2.cs", GH2 + "OpenNest2Component.cs"),
    "Collision": (GH1 + "component_nest.cs", GH2 + "OpenNestCollisionComponent.cs"),
    "Constructive": (
        GH1 + "OpenNestConstructiveComponent.cs",
        GH2 + "OpenNestConstructiveComponent.cs",
    ),
}
WHERE = {
    "cpp": [HPP],
    "small": [HPP],
    "cs": [NESTING],
    "gh": [CATALOG],
    "rhino": [COMMAND, COMMAND_OPTIONS],
    "mcp": [SERVER, "src/api/mcp/src/opennest_mcp/models.py"],
}


def read(path):
    return calls_on_one_line((ROOT / path).read_text(encoding="utf-8-sig"))


def value(text):
    """Defaults of different languages in one form: 0.0f, 0.0 and 0 are 0; true, True and 1 are 1."""
    text = str(text).strip().strip("\"'").replace("::", ".")
    text = {"true": "1", "false": "0", "off": "0", "null": "none"}.get(
        text.lower().rsplit(".", 1)[-1] if text[:1].isalpha() else text.lower(), text
    )

    try:
        return f"{float(text):g}"
    except ValueError:
        return text.lower()


def fields(body, types):
    """name -> default of `type a = 1, b = 2;` in C++ and C#."""
    out = {}

    for line in re.findall(
        rf"^\s*(?:public\s+)?(?:{types})\s+(\w+\s*=[^;(]*|\w+(?:\s*,\s*\w+)*);",
        re.sub(r";[ \t]*", ";\n", re.sub(r"//[^\n]*", "", body)),
        re.M,
    ):
        for part in line.split(","):
            name, _, default = part.partition("=")
            out[name.strip()] = default.strip() or "0"

    return out


def block(text, start, end):
    at = text.index(start)
    return text[at : text.index(end, at)]


def signature(function):
    a = function.args
    names = [x.arg for x in a.args + a.kwonlyargs]
    defaults = [None] * (len(a.args) - len(a.defaults)) + a.defaults + a.kw_defaults

    return {
        n: ast.unparse(d) if d is not None else "" for n, d in zip(names, defaults) if n != "self"
    }


def compas(folder):
    """Parameters of the solvers of compas_nest, and the fields of the C structs that its modules bind."""
    out = {"solvers": {}, "fields": {}}

    for file, name in (
        ("nfp", "opennest"),
        ("collision", "opennest_collision"),
        ("constructive", "opennest_constructive"),
    ):
        tree = ast.parse(
            (folder / "src" / "compas_nest" / (file + ".py")).read_text(encoding="utf-8")
        )
        cls = next(c for c in tree.body if isinstance(c, ast.ClassDef) and c.name == name)
        out["solvers"][name] = signature(
            next(f for f in cls.body if isinstance(f, ast.FunctionDef) and f.name == "__init__")
        )

    for module, structs in (
        ("_nfp_nest", ("NfpParams", "NfpOptions")),
        ("_nest_physics", ("NpParams",)),
        ("_constructive", ("NcParams",)),
    ):
        tree = ast.parse(
            (folder / "src" / "compas_nest" / (module + ".pyi")).read_text(encoding="utf-8")
        )

        for cls in tree.body:
            if isinstance(cls, ast.ClassDef) and cls.name in structs:
                out["fields"][cls.name] = sorted(
                    {
                        f.name
                        for f in cls.body
                        if isinstance(f, ast.FunctionDef) and not f.name.startswith("_")
                    }
                )

    return out


def grasshopper():
    """solver -> key -> default. The text of every solver's list in the catalog, and the input that limits the search."""
    text, out = read(CATALOG), {}
    order = re.search(
        r'NestOption Order\(\)\s*=>\s*NestOption\.Choice\("(\w+)".*?new\[\] \{([^}]*)\}, (\d+)',
        text,
        re.S,
    )
    fewer = re.search(
        r'NestOption FewerSheets\(\)\s*=>\s*NestOption\.Choice\("(\w+)", "[^"]*", new\[\] \{[^}]*\}, new\[\] \{([^}]*)\}, (\d+)',
        text,
    )

    for solver, method in (
        ("NFP", "OpenNest2"),
        ("Collision", "Collision"),
        ("Constructive", "Constructive"),
    ):
        body, found = block(text, f"List<NestOption> {method}()", "};"), {}

        for key, default in re.findall(r'NestOption\.Number\("(\w+)", "[^"]*", ([\d.]+),', body):
            found[key] = default

        for key, tokens, index in re.findall(
            r'NestOption\.Choice\("(\w+)", "[^"]*", new\[\] \{[^}]*\}, new\[\] \{([^}]*)\}, (\d+)',
            body,
        ):
            found[key] = re.findall(r'"(.*?)"', tokens)[int(index)]

        found.update(
            {
                key: default
                for key, default in re.findall(
                    r'NestOption\.Text\("(\w+)", "[^"]*", "([^"]*)"', body
                )
            }
        )

        if re.search(r"^\s*Order\(\),", body, re.M):
            found[order[1]] = re.findall(r'"(.*?)"', order[2])[int(order[3])]

        if re.search(r"^\s*FewerSheets\(\),", body, re.M):
            found[fewer[1]] = re.findall(r'"(.*?)"', fewer[2])[int(fewer[3])]

        out[solver] = found

    return out


def budget(solver):
    """Name and default of the Iterations or Seconds input in Grasshopper 1 and 2."""
    known = {
        "DefaultSeconds": re.search(r"DefaultSeconds = (\d+)", read(BUDGET["Constructive"][0]))[1]
    }
    one = re.search(
        r'Add\w+Parameter\("(Iterations|Seconds)".*?GH_ParamAccess\.item, (\w+)\)',
        read(BUDGET[solver][0]),
    )
    two = re.search(
        r'inputs\.Add\w+\("(Iterations|Seconds)".*?\.Set\((?:\w+\.)?(\w+)\)',
        read(BUDGET[solver][1]),
        re.S,
    )

    return [(m[1], known.get(m[2], m[2])) for m in (one, two)]


def opennest1():
    one = dict(
        re.findall(
            r'Add\w+Parameter\("(\w+)",.*GH_ParamAccess\.item, ([\w.]+)\)',
            read(GH1 + "component_nest1.cs"),
        )
    )
    two = {}

    for line in read(GH2 + "OpenNest1Component.cs").splitlines():
        if m := re.search(r'inputs\.Add\w+\("(\w+)".*\.Set\(([\w.]+)\)', line):
            two[m[1]] = m[2]

    return one, two


def sources(compas_api):
    """interface -> solver -> name -> default, as the code has it. The solver "" stands for all."""
    hpp, command = read(HPP), read(COMMAND) + read(COMMAND_OPTIONS)
    nesting = block(hpp, "\nclass nesting {", "int add_sheet(")
    cs = block(read(NESTING), "class Nesting", "internal sealed class Shape")
    one, _ = opennest1()
    statics = {}

    for line in re.findall(r"^\s*static (?:int|double|bool) (s_[^;]*);", command, re.M):
        statics.update(
            {k.strip(): v.strip() for k, v in (part.split("=") for part in line.split(","))}
        )

    statics = {k: known_seconds(v) for k, v in statics.items()}
    server = ast.parse(read(SERVER))
    nest = next(f for f in server.body if isinstance(f, ast.AsyncFunctionDef) and f.name == "nest")
    rhino = {"NFP": "s_nfp", "Collision": "s_col", "Constructive": "s_con"}
    gh = grasshopper()

    for solver in gh:
        (name, default), _ = budget(solver)
        gh[solver][name] = default

    small = {
        s: fields(block(hpp, f"\nstruct {name} {{", "solve(const nest_geo"), "bool|int|double")
        for s, name in (("NFP", "opennest_nfp"), ("Collision", "opennest_collision"))
    }

    return {
        "cpp": {"": fields(nesting, "bool|int|double|part_order")},
        "small": small,
        "cs": {"": fields(cs, "bool|int|double|PartOrder")},
        "py": {s: compas_api["solvers"][name] for s, name in SOLVERS.items()},
        "gh": gh,
        "gh1": {"NFP": one | {"Input Order": "0"}},
        "rhino": {
            s: {k: v for k, v in statics.items() if k.startswith(p)} for s, p in rhino.items()
        }
        | {"": {k: v for k, v in statics.items() if not k.startswith(tuple(rhino.values()))}},
        "mcp": {"": signature(nest)},
    }


def known_seconds(text):
    return (
        re.search(r"DefaultSeconds = (\d+)", read(BUDGET["Constructive"][0]))[1]
        if text.endswith("DefaultSeconds")
        else text
    )


def solvers_of(row):
    return list(SOLVERS) if row.solver == "all" else row.solver.split(", ")


def cell(text):
    name, has, default = text.partition("=")
    return name, default if has else None


def compare(code, header):
    faults, named = [], {k: set() for k in INTERFACES}

    def fault(text):
        return text in faults or faults.append(text)

    for row in OPTIONS:
        title = f"{row.solver}, {row.option}"
        defaults = {}

        for interface, text in row.cells.items():
            if interface not in INTERFACES:
                fault(f"api_options.py, {title}: there is no interface {interface!r}")
                continue

            if text.startswith("~"):
                named[interface] |= {
                    (s, word) for s in solvers_of(row) for word in re.findall(r"\w+", text)
                }
                continue

            name, default = cell(text)

            if interface == "c":
                struct, _, field = name.partition(".")
                named["c"].add((struct, field))

                if field not in [f for _, f in header.structs.get(struct, [])]:
                    fault(f"{title}: the C struct {struct} has no field {field}")

                continue

            for solver in solvers_of(row):
                found = code[interface].get("", {}) | code[interface].get(solver, {})

                if not code[interface].get("") and solver not in code[interface]:
                    continue

                if name not in found:
                    if (
                        len(solvers_of(row)) > 1
                        and row.solver != "all"
                        or row.solver == "all"
                        and any(name in d for d in code[interface].values())
                    ):
                        continue

                    fault(
                        f"{title}: {INTERFACES[interface]} has no option {name} any more. Restore it, or change its row in api_options.py"
                    )
                    continue

                named[interface].add((solver, name))

                if value(found[name]) != value(default):
                    fault(
                        f"{title}: the default of {name} in {INTERFACES[interface]} is {found[name]}, api_options.py says {default}. "
                        "If that is meant, change the row there, and the other interfaces with it or the reason"
                    )

            defaults[interface] = value(default)

        differs = len(set(defaults.values())) > 1
        absent = [
            INTERFACES[i]
            for i in INTERFACES
            if i not in row.cells
            and not (i == "gh1" and row.solver in ("Collision", "Constructive"))
            and not (i == "small" and row.solver == "Constructive")
            and i != "c"
        ]

        if (differs or absent) and not row.why:
            fault(
                f"{title}: "
                + ("the defaults differ" if differs else "missing in " + ", ".join(absent))
                + ", and api_options.py gives no reason"
            )

        if (
            row.kind not in ("same", "intended", "harmless", "trap")
            or row.kind == "same"
            and differs
        ):
            fault(f"api_options.py, {title}: kind is {row.kind!r}")

    # the other way round: every option in the code stands in a row
    for interface, by_solver in code.items():
        known = {n for _, n in named[interface]} | set(NO_OPTION.get(interface, {}))

        for solver, options in by_solver.items():
            for name in options:
                if name not in NO_OPTION.get(interface, {}) and (
                    (solver, name) not in named[interface] if solver else name not in known
                ):
                    fault(
                        f"{solver or 'every solver'}: {INTERFACES[interface]} has the option {name}, api_options.py does not know it. "
                        "Add a row: the option in the other interfaces, or the reason why it is not there"
                    )

    for interface, names in NO_OPTION.items():
        for name in names:
            if not any(name in options for options in code[interface].values()):
                fault(f"api_options.py, NO_OPTION: {INTERFACES[interface]} has no {name}")

    for struct, fine in NO_FIELD.items():
        for _, field in header.structs[struct]:
            if (
                (struct, field) not in named["c"]
                and field not in fine
                and field not in UNUSED.get(struct, ())
            ):
                fault(f"C struct {struct}: the field {field} stands in no row of api_options.py")

    return faults


UNUSED = {
    "NfpParams": ("useHoles", "exploreConcave", "clipByHull", "clipByRects", "simplify")
}  # the engine ignores them


def compare_results():
    faults = []

    for row in RESULTS:
        for interface, text in row.cells.items():
            if text.startswith("~") or interface in ("py", "c") or interface == "gh":
                continue

            if not any(
                re.search(rf"\b{re.escape(text)}\b", read(f))
                for f in WHERE[interface]
                if (ROOT / f).exists()
            ):
                faults.append(f"results, {row.option}: {INTERFACES[interface]} has no {text}")

    return faults


def compare_grasshopper():
    """Grasshopper 1 and 2 must have the same inputs with the same defaults; the option list is shared."""
    faults = []

    for solver in BUDGET:
        one, two = budget(solver)

        if (one[0], value(one[1])) != (two[0], value(two[1])):
            faults.append(
                f"{solver}: {one[0]} = {one[1]} in Grasshopper 1, {two[0]} = {two[1]} in Grasshopper 2"
            )

    one, two = opennest1()

    for name in sorted(set(one) | set(two)):
        if name != "Run" and value(one.get(name, "missing")) != value(two.get(name, "missing")):
            faults.append(
                f"OpenNest1: {name} = {one.get(name, 'missing')} in Grasshopper 1, {two.get(name, 'missing')} in Grasshopper 2"
            )

    return faults


def c_lines(header):
    def kinds(items):
        return ", ".join(f"{k} {n}" for k, n in items)

    lines = [
        f"{library}: {result} {name}({kinds(arguments)})"
        for name, (library, result, arguments) in header.functions.items()
    ]
    lines += [
        f"callback {name}: {result} ({kinds(arguments)})"
        for name, (result, arguments) in header.callbacks.items()
    ]

    return lines + [
        f"struct {name}: {k} {n}" for name, items in header.structs.items() for k, n in items
    ]


def compare_c(header, write):
    """Against the checked-in list: nothing disappears or changes, struct fields keep their order."""
    now, faults = c_lines(header), []
    before = (
        [
            line
            for line in C_LIST.read_text(encoding="utf-8").splitlines()
            if line and not line.startswith("#")
        ]
        if C_LIST.exists()
        else []
    )
    gone = [line for line in before if line not in now]
    faults += [
        f"C API: changed or removed: {line}. It is append-only: programs that are already built call it like this"
        for line in gone
    ]

    for name in header.structs:

        def mine(lines):
            return [line for line in lines if line.startswith(f"struct {name}: ")]

        if not gone and mine(now)[: len(mine(before))] != mine(before):
            faults.append(f"C API: a new field stands inside struct {name}. It has to come last")

    new = [line for line in now if line not in before]

    if write and not faults:
        C_LIST.write_text(
            "# C functions and structs, written by consistency_test.py --write. Lines are added, never changed or removed.\n"
            + "\n".join(now)
            + "\n",
            encoding="utf-8",
        )
    elif new:
        faults += [
            f"C API: new: {line}. Declare it in the other interfaces, then run consistency_test.py --write"
            for line in new
        ]

    return faults


def compare_copies(header):
    """The structs and calls that opennest.hpp and the C# files write down again."""
    faults, hpp = [], re.sub(r"//[^\n]*", "", read(HPP))

    def plain(text):
        return (
            text.lower()
            .replace("_", "")
            .replace("std::", "")
            .replace("int64t", "longlong")
            .replace(" ", "")
        )

    pairs = {
        "NfpParams": "NfpParams",
        "NfpOptions": "NfpOptions",
        "NpParams": "NpParams",
        "on_placement": "on_placement",
        "on_nest_options": "on_nest_options",
    }

    for name, mine in pairs.items():
        found = re.search(rf"struct {mine}\s*\{{([^}}]*)\}}", hpp)

        if not found:
            faults.append(f"opennest.hpp: struct {mine} is not there")
            continue

        got = [
            (plain(k), plain(n))
            for line in found[1].split(";")
            if line.strip()
            for k, n in header.fields(" ".join(line.split()))
        ]
        want = [(plain(k), plain(n)) for k, n in header.structs[name]]

        if got != want:
            at = next(
                (i for i, (a, b) in enumerate(zip(got, want)) if a != b), min(len(got), len(want))
            )
            faults.append(
                f"opennest.hpp: struct {mine} is not the one of the C header, from field {at + 1} ({(want + [('', 'one too many')])[at][1]}) on"
            )

    declared = {}

    for file in sorted((ROOT / "src").rglob("*.cs")):
        if {"obj", "bin"} & set(file.parts):
            continue

        text = file.read_text(encoding="utf-8-sig")

        if "DllImport" not in text:
            continue

        text = re.sub(r"//[^\n]*", "", text)

        for name, args in re.findall(
            r"\bstatic\s+extern\s+(?:unsafe\s+)?[\w.\[\]]+\s+(\w+)\s*\(((?:[^()]|\([^()]*\))*)\)\s*;",
            text,
        ):
            args = re.sub(r"\[[^\[\]]*\([^()]*\)\]|\[(?:In|Out)(?:, *(?:In|Out))?\]", "", args)
            declared.setdefault(name, []).append(
                (file.name, len([a for a in args.split(",") if a.strip()]))
            )

    for name, (_, _, arguments) in header.functions.items():
        for file, count in declared.get(name, []):
            if count != len(arguments):
                faults.append(f"{name}: {len(arguments)} arguments in C, {count} in {file}")

        if name not in declared:
            faults.append(f"{name}: a C function without a declaration in C#")

    return faults


def compare_binding(api, header):
    faults = []

    for struct, bound in api["fields"].items():
        names = {n for _, n in header.structs[struct]}
        faults += [
            f"compas_nest does not bind {struct}.{n}"
            for n in sorted(
                names - set(bound) - set(NOT_BOUND.get(struct, {})) - set(UNUSED.get(struct, ()))
            )
        ]
        faults += [
            f"compas_nest binds {struct}.{n}, the C header has no such field"
            for n in sorted(set(bound) - names)
        ]

    return faults


def table():
    """The rows for people."""

    def show(text):
        return (
            "–"
            if text is None
            else text[1:].strip()
            if text.startswith("~")
            else f"`{text.replace('=', ' = ')}`"
        )

    kinds = {"same": "same", "intended": "intended", "harmless": "harmless", "trap": "**trap**"}
    lines = [
        "# Options and results in every interface",
        "",
        "Written by `python tools/api_test/consistency_test.py --write` from `tools/api_test/api_options.py`. The test compares that list with the code on every run of `tools/run_tests.py`.",
        "",
        "- `name = default`. – = the interface does not have it. C fields have no default.",
        "- Same: nothing differs. Intended: a reason stands in the row. Harmless: another start value. **Trap**: a user can be misled.",
        "- Lengths are in model units, the MCP server takes its `units`. Grasshopper stands for Grasshopper 1, Grasshopper 2 and Nest Options, which share one list.",
        "- C++ has the class `nesting` with the options of the C# class `Nesting`, and the older structs `opennest_nfp` and `opennest_collision` with their own defaults, superseded by it.",
        "",
    ]

    def part(title, rows, heads):
        out = [
            f"## {title}",
            "",
            "| "
            + " | ".join(["Name", "Meaning", *(INTERFACES[h] for h in heads), "Difference"])
            + " |",
            "|" + " --- |" * (len(heads) + 3),
        ]

        for r in rows:
            out.append(
                "| "
                + " | ".join(
                    [
                        f"**{r.option}**" + (f" ({r.solver})" if "," in r.solver else ""),
                        r.meaning.replace("|", "\\|") or " ",
                        *(show(r.cells.get(h)) for h in heads),
                        kinds[r.kind] + (f". {r.why}" if r.why else ""),
                    ]
                )
                + " |"
            )

        return out + [""]

    for solver in SOLVERS:
        rows = [r for r in OPTIONS if r.solver == solver]
        lines += part(solver, rows, [h for h in INTERFACES if any(h in r.cells for r in rows)])

    lines += part(
        "More than one solver", [r for r in OPTIONS if r.solver not in SOLVERS], list(INTERFACES)
    )
    lines += part("Results", RESULTS, [h for h in INTERFACES if h != "gh1"])

    return "\n".join(lines)


def main():
    ap = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    ap.add_argument("--write", action="store_true")
    ap.add_argument("--compas", metavar="FOLDER")
    a = ap.parse_args()
    header = Header()
    listed = json.loads(COMPAS_LIST.read_text(encoding="utf-8")) if COMPAS_LIST.exists() else None
    api = compas(Path(a.compas)) if a.compas else listed
    faults = []

    if a.compas and a.write:
        COMPAS_LIST.write_text(json.dumps(api, indent=1) + "\n", encoding="utf-8", newline="\n")
    elif a.compas and api != listed:
        faults.append(
            "compas_nest_api.json is older than the checkout: run consistency_test.py --write --compas FOLDER"
        )

    faults += compare_c(header, a.write) + compare_copies(header) + compare_binding(api, header)
    faults += compare(sources(api), header) + compare_grasshopper() + compare_results()

    if a.write:
        TABLE.write_text(table(), encoding="utf-8", newline="\n")
    elif not TABLE.exists() or TABLE.read_text(encoding="utf-8") != table():
        faults.append(
            "tools/api_test/API_CONSISTENCY.md is older than api_options.py: run consistency_test.py --write"
        )

    for text in faults:
        print("FAIL  " + text)

    print(
        f"{len(faults)} differences without a reason"
        if faults
        else f"ok    {len(OPTIONS)} options and {len(header.functions)} C functions are in step"
    )

    return 1 if faults else 0


if __name__ == "__main__":
    sys.exit(main())
