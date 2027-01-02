"""Compares the C# declarations of the C API with the C headers. Exit code 0 = they agree.

    python tools/api_test/api_test.py                  the declarations in src/api/dotnet/opennest_net (and so in the plug-ins)
    python tools/api_test/api_test.py --table FILE     writes every function, struct and field side by side

The C side is read from the headers; sizes, offsets and error codes come from a small program built with the C++
compiler. The C# side is what the .NET runtime makes of the declarations (Program.cs here). A function that has no
business in C# goes into NOT_IN_CSHARP with the reason. nesting_test.py and examples_test.py run what is declared.
"""

import argparse
import json
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent.parent
HERE = Path(__file__).resolve().parent
HEADERS = {
    "nfp_nest": [
        "src/cpp/nfp/capi/nfp_nest_capi.h",
        "src/cpp/core/on_core_capi.h",
        "src/cpp/core/mesh_unroll_capi.h",
    ],
    "nest_physics": ["src/cpp/collision/nest_physics_capi.h"],
    "nest_constructive": ["src/cpp/constructive/include/nest_constructive.h"],
    "nest_spectral": ["src/cpp/packing_3d/nest_spectral_capi.h"],
}
NOT_IN_CSHARP = {}
VALUES = {
    "int": "Int32",
    "double": "Double",
    "long long": "Int64",
    "int64_t": "Int64",
    "void": "Void",
}


class Header:
    """Functions, structs, callbacks, error codes and flags of the C headers."""

    def __init__(self):
        self.functions, self.structs, self.callbacks, self.codes, self.flags = {}, {}, {}, [], {}

        for library, files in HEADERS.items():
            for file in files:
                self.read(library, (ROOT / file).read_text(encoding="utf-8"))

    def read(self, library, text):
        if library == "nest_constructive":
            comment = re.search(
                r"typedef struct NcParams.*?rotations,\s*flags;\s*/\*(.*?)\*/", text, re.S
            ).group(1)

            for bit in re.findall(r"\bbit (\d+):", comment):
                self.flags[1 << int(bit)] = library

            for value in re.findall(r"^\s+(\d+)\s+[a-z]", comment.split("4, 8, 32")[0], re.M):
                self.flags[int(value)] = library

        self.codes += re.findall(r"^\s*#\s*define\s+(ON_ERR_\w+)\s+\(", text, re.M)
        text = re.sub(r"/\*.*?\*/", " ", text, flags=re.S)
        text = re.sub(r"//[^\n]*", " ", text)
        text = re.sub(r"^[ \t]*#[^\n]*(\\\n[^\n]*)*", " ", text, flags=re.M)

        for body, name in re.findall(r"typedef\s+struct\s+\w*\s*\{(.*?)\}\s*(\w+)\s*;", text, re.S):
            self.structs[name] = [
                field for line in body.split(";") if line.strip() for field in self.fields(line)
            ]

        for result, name, args in re.findall(
            r"typedef\s+([\w ]+?)\s*\(\s*\*\s*(\w+)\s*\)\s*\(([^)]*)\)\s*;", text
        ):
            self.callbacks[name] = (result.strip(), self.arguments(args))

        found = re.findall(
            r"\b(?:NFP_API|ON_API|NP_EXPORT|NC_API|NS_EXPORT)\s+([\w\s*]+?)\b(\w+)\s*\(([^)]*)\)\s*;",
            text,
        )
        marked = len(re.findall(r"\b(?:NFP_API|ON_API|NP_EXPORT|NC_API|NS_EXPORT)\b", text))

        if marked != len(found):
            raise SystemExit(
                f"{library}: {marked} exported functions in the header, but only {len(found)} could be read"
            )

        for result, name, args in found:
            self.functions[name] = (library, self.type(result), self.arguments(args))

    @staticmethod
    def type(text):
        return re.sub(r"\s*\*\s*", "*", " ".join(text.split()))

    def fields(self, line):
        first, *more = [part.strip() for part in line.split(",")]
        kind, name = re.match(r"(.*?[\s*])(\w+)$", first, re.S).groups()

        return [(self.type(kind), n) for n in [name] + more]

    def arguments(self, text):
        return [] if text.strip() in ("", "void") else [self.fields(a)[0] for a in text.split(",")]


def dotnet():
    """The .NET program, or None."""
    root = os.environ.get("DOTNET_ROOT")
    file = Path(root, "dotnet" + (".exe" if os.name == "nt" else "")) if root else None

    return str(file) if file and file.exists() else shutil.which("dotnet")


def build(net):
    """Builds Program.cs here and returns the folder with the program."""
    output(
        [
            net,
            "build",
            HERE / "api_test.csproj",
            "-c",
            "Release",
            "-m:1",
            "-nodeReuse:false",
            "-p:UseSharedCompilation=false",
        ]
    )

    return HERE / "bin" / "Release" / "net8.0"


def output(command, **options):
    p = subprocess.run(
        [str(c) for c in command], capture_output=True, text=True, encoding="utf-8", **options
    )

    if p.returncode:
        raise SystemExit(" ".join(map(str, command)) + "\n" + (p.stdout + p.stderr)[-3000:])

    return p.stdout


def measure(header, folder):
    """Size of every C struct, offset of its fields, and the error codes, printed by a compiled program."""
    lines = ["#include <cstddef>", "#include <cstdio>"] + [
        f'#include "{(ROOT / f).as_posix()}"' for files in HEADERS.values() for f in files
    ]
    lines.append("int main() {")

    for name, fields in header.structs.items():
        lines.append(f'  std::printf("{name} %zu\\n", sizeof({name}));')
        lines += [f'  std::printf("{name}.{f} %zu\\n", offsetof({name}, {f}));' for _, f in fields]

    lines += [f'  std::printf("{code} %d\\n", {code});' for code in header.codes] + [
        "  return 0;",
        "}",
        "",
    ]
    folder.mkdir(parents=True, exist_ok=True)
    source, text = folder / "layout.cpp", "\n".join(lines)

    if not source.exists() or source.read_text(encoding="utf-8") != text:
        source.write_text(text, encoding="utf-8")

    (folder / "CMakeLists.txt").write_text(
        "cmake_minimum_required(VERSION 3.16)\nproject(layout CXX)\nset(CMAKE_CXX_STANDARD 17)\nadd_executable(layout layout.cpp)\n",
        encoding="utf-8",
    )
    output(
        ["cmake", "-S", folder, "-B", folder / "build", *(["-A", "x64"] if os.name == "nt" else [])]
    )
    output(["cmake", "--build", folder / "build", "--config", "Release"])
    exe = "layout.exe" if os.name == "nt" else "layout"
    program = next(
        p for p in (folder / "build" / "Release" / exe, folder / "build" / exe) if p.exists()
    )

    return {
        name: int(value)
        for name, value in (line.split() for line in output([program]).splitlines())
    }


class Comparison:
    def __init__(self, header, sizes, managed, whole):
        self.header, self.sizes, self.managed, self.whole = header, sizes, managed, whole
        self.faults, self.pairs = [], {}

    def fault(self, text):
        if text not in self.faults:
            self.faults.append(text)

    def matches(self, c, parameter, where):
        """Whether C# may use this type for the C type."""
        cs, constant = parameter["type"], c.startswith("const ")
        c = re.sub(r"\bconst\b\s*", "", c).strip()

        if c in VALUES:
            return cs == VALUES[c]

        if c in self.header.callbacks:
            return cs.startswith("delegate ") and self.callback(c, cs[9:]) or cs == "IntPtr"

        if c in self.header.structs:
            return cs.startswith("struct ") and self.struct(c, cs[7:])

        target = c[:-1]

        if not c.endswith("*") or cs == "IntPtr":
            return cs == "IntPtr"

        if target in ("char", "unsigned char"):
            if cs == "String" and not parameter["utf8"] and "path" not in parameter["name"]:
                self.fault(
                    f"{where}: the text is UTF-8 in C, but C# passes it in the code page of the computer"
                )

            return cs == "Byte[]" or cs == "String" and constant and target == "char"

        if parameter["only_out"] and constant:
            return False

        inner = cs[4:] if cs.startswith("ref ") else cs[:-2] if cs.endswith("[]") else ""

        if target in self.header.structs:
            return inner.startswith("struct ") and self.struct(target, inner[7:])

        if target in VALUES and target != "void":
            return inner == VALUES[target]

        return cs == "handle"

    def callback(self, c, cs):
        managed, (result, arguments) = self.managed["types"][cs], self.header.callbacks[c]

        if not managed["cdecl"]:
            self.fault(f"{c}: {cs} is not cdecl")

        if (
            managed["returns"] != VALUES[result]
            or len(managed["parameters"]) != len(arguments)
            or not all(self.matches(t, p, c) for (t, _), p in zip(arguments, managed["parameters"]))
        ):
            self.fault(f"{c}: {cs} has another signature")

        self.pairs[c] = cs

        return True

    def struct(self, c, cs):
        if self.pairs.get(c) == cs:
            return True

        self.pairs[c] = cs
        managed, fields = self.managed["types"][cs], self.header.structs[c]
        # a struct that starts with its own size may stop earlier; only the examples do that
        sized = fields[0][1].lower().replace("_", "") == "structsize"

        if len(managed["fields"]) != len(fields) and (
            self.whole or not sized or len(managed["fields"]) > len(fields)
        ):
            names = [f["name"] for f in managed["fields"]]
            more = [f for _, f in fields[len(names) :]] or names[len(fields) :]
            self.fault(f"{c}: {len(fields)} fields in C, {len(names)} in {cs} ({', '.join(more)})")
        elif len(managed["fields"]) == len(fields) and managed["size"] != self.sizes[c]:
            self.fault(f"{c}: {self.sizes[c]} bytes in C, {managed['size']} in {cs}")

        for (kind, name), field in zip(fields, managed["fields"]):
            if name.lower().replace("_", "") != field["name"].lower().replace("_", ""):
                self.fault(f"{c}.{name}: {cs} has {field['name']} in its place")
            elif field["offset"] != self.sizes[f"{c}.{name}"]:
                self.fault(
                    f"{c}.{name}: at byte {self.sizes[f'{c}.{name}']} in C, {field['offset']} in {cs}"
                )
            elif not self.matches(kind, dict(field, only_out=False, utf8=False), c):
                self.fault(f"{c}.{name}: {kind} in C, {field['type']} in {cs}")

        return True

    def run(self):
        declared = {}

        for f in self.managed["functions"]:
            name = f["name"]
            declared.setdefault(name, []).append(f)

            if name not in self.header.functions:
                self.fault(f"{name}: declared in {f['where']}, but in no C header")
                continue

            library, result, arguments = self.header.functions[name]

            if f["library"] != library or not f["cdecl"]:
                self.fault(
                    f"{name}: declared for {f['library']}{'' if f['cdecl'] else ', not cdecl'}; it is in {library}, cdecl"
                )

            if f["returns"] != (VALUES.get(result) or "IntPtr") and not (
                result.endswith("*") and f["returns"] == "handle"
            ):
                self.fault(f"{name}: returns {result} in C, {f['returns']} in C#")

            if len(f["parameters"]) != len(arguments):
                self.fault(f"{name}: {len(arguments)} arguments in C, {len(f['parameters'])} in C#")
                continue

            for i, ((kind, argument), p) in enumerate(zip(arguments, f["parameters"])):
                if not self.matches(kind, p, name):
                    self.fault(
                        f"{name}: argument {i + 1} ({argument}) is {kind} in C, {p['type']} in C#"
                    )

        if self.whole:
            self.complete(declared)

        return declared

    def complete(self, declared):
        for name in self.header.functions:
            if name not in declared and name not in NOT_IN_CSHARP:
                self.fault(f"{name}: not declared in C#")

        for name in NOT_IN_CSHARP:
            if name in declared or name not in self.header.functions:
                self.fault(f"{name}: no longer belongs into NOT_IN_CSHARP")

        constants = self.managed["constants"]

        for code in self.header.codes:
            if (code[3:], self.sizes[code]) not in [(k["name"], k["value"]) for k in constants]:
                self.fault(
                    f"{code} = {self.sizes[code]}: no constant {code[3:]} with this value in C#"
                )

        flags = {k["value"]: k["name"] for k in constants if k["type"] == "NestConstructive.Native"}

        for value in sorted(set(flags) ^ set(self.header.flags)):
            self.fault(
                f"NcParams.flags {value}: "
                + (
                    f"{flags[value]} in C#, not in the header"
                    if value in flags
                    else "no constant in NestConstructive.Native"
                )
            )

        for file in sorted((ROOT / "src").rglob("*.cs")):
            if (
                not {"obj", "bin"} & set(file.parts)
                and file.name not in PROJECT
                and re.search(r"\[[\w.]*DllImport\(", file.read_text(encoding="utf-8"))
            ):
                self.fault(
                    f"{file.relative_to(ROOT).as_posix()}: declares a C function that this test does not see; put it into a file of src/api/dotnet/opennest_net"
                )


PROJECT = set(
    re.findall(
        r'(\w+\.cs)"',
        (ROOT / "src/api/dotnet/opennest_net/opennest_net.csproj").read_text(encoding="utf-8"),
    )
)


def write_table(file, header, sizes, comparison, declared):
    lines = [
        "# C API and its C# declarations",
        "",
        "| C function | library | C# | reachable | C arguments | C# arguments |",
        "|---|---|---|---|---|---|",
    ]

    for name, (library, result, arguments) in header.functions.items():
        found = declared.get(name)
        lines.append(
            f"| `{name}` | {library} | "
            + (
                ", ".join(sorted({f["where"] for f in found}))
                if found
                else "**" + NOT_IN_CSHARP.get(name, "missing") + "**"
            )
            + f" | {'yes' if found and any(f['reachable'] for f in found) else 'no'} | {result} ({', '.join(k for k, _ in arguments)}) | "
            + "<br>".join(
                f"{f['returns']} ({', '.join(('out ' + p['type'][4:]) if p['only_out'] else p['type'] for p in f['parameters'])})"
                for f in found or []
            )
            + " |"
        )

    for name, fields in header.structs.items():
        cs = comparison.pairs.get(name)
        managed = comparison.managed["types"][cs] if cs else {"size": "-", "fields": []}
        lines += [
            "",
            f"## {name} / {cs or 'missing'}",
            "",
            f"{sizes[name]} bytes in C, {managed['size']} in C#",
            "",
            "| byte C | type | field | byte C# | type | field |",
            "|---|---|---|---|---|---|",
        ]

        for i, (kind, field) in enumerate(fields):
            m = (
                managed["fields"][i]
                if i < len(managed["fields"])
                else {"offset": "", "type": "**missing**", "name": ""}
            )
            lines.append(
                f"| {sizes[name + '.' + field]} | {kind} | {field} | {m['offset']} | {m['type']} | {m['name']} |"
            )

    names = {
        k["value"]: k["name"]
        for k in comparison.managed["constants"]
        if k["type"] == "NestConstructive.Native"
    }
    lines += ["", "## Values of NcParams.flags", "", "| value | C# |", "|---|---|"] + [
        f"| {v} | {names.get(v, '**missing**')} |" for v in sorted(header.flags)
    ]
    lines += ["", "## Error codes", ""] + [f"- {c} = {sizes[c]}" for c in header.codes]
    lines += ["", "## Differences", ""] + ([f"- {f}" for f in comparison.faults] or ["none"])
    Path(file).write_text("\n".join(lines) + "\n", encoding="utf-8")


def main():
    ap = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    ap.add_argument(
        "--build",
        default=str(ROOT / "build" / "tests" / "api"),
        help="folder for the small program",
    )
    ap.add_argument("--table", metavar="FILE")
    a = ap.parse_args()
    header = Header()
    sizes = measure(header, Path(a.build))
    net = dotnet()

    if not net:
        raise SystemExit("the .NET SDK is missing")

    out = build(net)
    library = str(out / "opennest_net.dll")
    managed = json.loads(output([net, out / "api_test.dll", library]))
    comparison = Comparison(header, sizes, managed[library], True)
    declared = comparison.run()

    if a.table:
        write_table(a.table, header, sizes, comparison, declared)

    for text in comparison.faults:
        print("FAIL  " + text)

    print(
        f"{len(header.functions)} functions, {len(header.structs)} structs, {len(header.flags)} flags compared, {len(comparison.faults)} differences"
    )

    return 1 if comparison.faults else 0


if __name__ == "__main__":
    sys.exit(main())
