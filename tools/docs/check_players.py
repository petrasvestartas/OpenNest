#!/usr/bin/env python3
"""Compares the components in the interactive examples with the source. No packages needed:  python tools/docs/check_players.py

Every OpenNest component of docs/assets/players/*.json must have the inputs and outputs that the present source gives it, in the
same order, in Grasshopper 1 and in Grasshopper 2. A fault means that the photos of that example are older than the component.
"""

import glob
import json
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "tools"))
from source_text import calls_on_one_line  # noqa: E402

STRING = r'"((?:[^"\\]|\\.)*)"'
NAMES = {
    "PackingBoxes": "Box Packing",
    "InscribeCircle": "Inscribed Circle",
    "PCA": "Principal Component Analysis",
    "Project": "Project to Plane",
    "BBoxEdges": "Bounding Box Edges",
}  # name in old files: present name

GRAIN = {
    "GrainInputs.Add(this);": ("Grain", "Not Opposite"),
    "GrainInputs.AddSheet(this);": ("Sheet Grain",),
    "PartsComponent.AddGrain(inputs);": ("Grain", "Not Opposite"),
}


# Inputs that are newer than the photos of the examples. New photos need Rhino: python
# tools/docs/players/photos.py, then empty this set.
NO_PHOTO_YET = set()


def read(file):
    return calls_on_one_line(open(file, encoding="utf-8-sig").read())


def block(text, at):
    """The text of the brackets or the => expression that starts behind `at`."""
    brace, arrow = text.find("{", at), text.find("=>", at)

    if 0 <= arrow < brace or brace < 0:
        return text[arrow : text.index(";", arrow)]

    depth, quoted = 0, False

    for i in range(brace, len(text)):
        c = text[i]

        if c == '"' and text[i - 1] != "\\":
            quoted = not quoted
        elif not quoted and c in "{}":
            depth += 1 if c == "{" else -1

            if not depth:
                return text[brace : i + 1]

    raise ValueError("bracket not closed")


class Source:
    def __init__(self, *folders):
        self.classes, self.consts = {}, {}

        for d, _, files in (
            found
            for folder in folders
            for found in os.walk(os.path.join(ROOT, "src", "api", folder))
        ):
            for f in files:
                if not f.endswith(".cs") or re.search(r"[\\/](obj|bin)([\\/]|$)", d):
                    continue

                text = re.sub(r"(?m)^\s*//.*$", "", read(os.path.join(d, f)))

                for line in re.findall(r"const string ([^;]*);", text):
                    self.consts.update(re.findall(r"(\w+) = " + STRING, line))

                for m in re.finditer(
                    r"(?m)^\s*(?:\[[^\]]*\]\s*)?(?:(?:public|internal|sealed|abstract|partial) )+class (\w+)(?:\s*:\s*(\w+))?",
                    text,
                ):
                    # a partial class: its base is named in one of the files
                    base, other = self.classes.get(m[1], (None, ""))
                    self.classes[m[1]] = (base or m[2], other + block(text, m.end()))

    def chain(self, name):
        while name in self.classes:
            base, text = self.classes[name]
            yield text
            name = base

    def method(self, cls, name):
        for text in self.chain(cls):
            m = re.search(
                r"(?m)^\s*(?:(?:public|protected|private|internal|override|static|virtual) )+void "
                + name
                + r"\(",
                text,
            )

            if m:
                return block(text, m.end())

        return ""

    def pins(self, cls, method, order=True):
        """[(name, short name)] in the order in which the method adds them. order: value of the switch for Keep Order."""
        body, out = self.method(cls, method), []

        if not order:
            body = re.sub(r"if \(keepOrder\)[^;]*;", "", body)

        for call, names in GRAIN.items():  # shared methods add these at their place
            body = body.replace(call, "".join(f'inputs.AddNumber("{n}", "{n}");' for n in names))

        for m in re.finditer(
            r"\b(?:pManager|inputs|outputs)\.Add(\w*)\(\s*([^;]*)|(?<!\.)\b((?:Add|Register)\w+)\((?:inputs|outputs|pManager)\b([^;]*)",
            body,
        ):
            if m[3]:
                out += self.pins(cls, m[3], ", false," not in m[4])
                continue

            m2 = (
                re.sub(r"^\w+\s*,\s*(?=\"[^\"]*\"\s*,\s*\"[^\"]*\"\s*,)", "", m[2])
                if m[1] == "Parameter"
                else m[2]
            )  # AddParameter(param, "Name", ...)
            words = re.match(rf"\s*(?:{STRING}|(\w+))\s*,\s*(?:{STRING}|(\w+))", m2)

            if words and (words[1] or words[2] in self.consts):
                out.append(
                    (words[1] or self.consts[words[2]], words[3] or self.consts.get(words[4], "?"))
                )
            elif "PartOrder" in m[2]:
                out.append(("Input Order", "Input Order"))
            elif "MakeOptionsInput" in m[2]:
                out.append(("Options", "Options"))
            elif (
                m[2].startswith("p)") and "BuildOptionInputs" in body or "MakeInput(option)" in m[2]
            ):
                out += options()
            else:  # var name = new Param_X { Name = "..", NickName = ".." }
                v = (
                    re.search(
                        r"\b\w+ " + m[2].split(")")[0] + r" = new Param_\w+\s*\{(.*?)\}", body, re.S
                    )
                    if re.match(r"\w+\)", m[2])
                    else None
                )

                if v and re.search(r"\bName = " + STRING, v[1]):
                    out.append(
                        (
                            re.search(r"\bName = " + STRING, v[1])[1],
                            re.search(r"NickName = " + STRING, v[1])[1],
                        )
                    )

        return out

    def component(self, name):
        """Class of the component that has this name."""

        for cls, (_, text) in self.classes.items():
            if re.search(r": base\(\s*(?:new Nomen\(\s*)?" + f'"{re.escape(name)}"', text):
                return cls


def options():
    text = read(os.path.join(ROOT, "src/api/grasshopper1/components/nest_options_catalog.cs"))
    body = block(
        text, text.index("new List<NestOption>", text.index("List<NestOption> OpenNest2()"))
    )
    row = r'NestOption\.\w+\("\w+", "([^"]+)"'

    def name(m):  # a row is written in the list or made by a function of its own
        return m[1] or re.search(row, block(text, text.index(f"NestOption {m[2]}()")))[1]

    return [(name(m),) * 2 for m in re.finditer(row + r"|^\s*(\w+)\(\),", body, re.M)]


def check():
    """Faults, how many components were compared, and the examples whose photos are older than an input."""
    one, two, faults, seen, old = (
        Source("grasshopper1", "dotnet"),
        Source("grasshopper2"),
        [],
        set(),
        set(),
    )

    for f in sorted(glob.glob(os.path.join(ROOT, "docs", "assets", "players", "*.json"))):
        if f.endswith("_gh1.json"):
            continue

        data, second = json.load(open(f, encoding="utf-8")), f.endswith("_gh2.json")
        source = two if second else one

        for n in data.get("nodes", []):
            if n["k"] != "comp":
                continue

            name = n["nm"]
            cls = source.component(NAMES.get(name, name))

            if not cls:
                if name in PAGES:
                    faults.append(f"{os.path.basename(f)}: {name} is not in the source")

                continue

            seen.add((second, name))

            for side, method in (
                ("in", "AddInputs" if second else "RegisterInputParams"),
                ("out", "AddOutputs" if second else "RegisterOutputParams"),
            ):
                want, have = source.pins(cls, method), [p["n"] for p in n[side]]
                missing = {
                    w
                    for w in want
                    if w[0] in NO_PHOTO_YET and w[1] not in have and w[0] not in have
                }

                if missing:
                    old.add(os.path.basename(f))
                    want = [w for w in want if w not in missing]

                if name == "Merge" and side == "in":  # more inputs with the + sign
                    want = want + want[-1:] * (len(have) - len(want))

                    if len(have) == len(want):
                        continue

                if len(have) != len(want) or any(h not in w for h, w in zip(have, want)):
                    faults.append(
                        f"{os.path.basename(f)}: {name} shows the {side}puts {have}, the source has {[w[0 if second else 1] for w in want]}"
                    )

    return faults, len(seen), sorted(old)


def pages():
    text = open(os.path.join(ROOT, "tools", "docs", "gen_players.py"), encoding="utf-8").read()
    return set(
        re.findall(r'"([^"]+)": \("', text[text.index("PAGES = {") : text.index("OPTION_ROWS")])
    )


PAGES = pages()


def note(old):
    return f"NOTE   {len(old)} examples have photos without the inputs {', '.join(sorted(NO_PHOTO_YET))}: take new ones"


def main():
    found, count, old = check()

    if old:
        print(note(old))

    print("\n".join("ERROR  " + e for e in found) or f"players check passed: {count} components")

    return len(found)


if __name__ == "__main__":
    sys.exit(bool(main()))
