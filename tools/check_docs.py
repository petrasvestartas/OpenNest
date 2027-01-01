#!/usr/bin/env python3
"""Check the docs against the repository. No packages needed:  python tools/check_docs.py

- every relative link and image in docs/**/*.md exists
- every example file under docs/ is linked from a page
- the two zips with all Grasshopper examples equal the single files
- every Grasshopper 2 file opens with the preview on and carries no pictures or private paths
- every Grasshopper definition lies inside the page, no component on another or on a wire
- every Grasshopper 1 file has the version that Rhino 8 and Rhino 9 open without a message (ghx_version.py)
- every OpenNest component in a .ghx exists in the source, with the inputs the file stores
- every component in the interactive examples has the inputs and outputs of the source (check_players.py)
- README.md shows the code of examples/hello, and its links and pictures exist
- docs/api/*/downloads/*.zip equal the sources under examples/downloads
"""

import os
import re
import sys
import xml.etree.ElementTree as ET
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools", "docs"))
import align_grasshopper  # noqa: E402
import check_players  # noqa: E402
import ghx_version  # noqa: E402
import pack_grasshopper_examples  # noqa: E402
from pack_examples import DATA  # noqa: E402
from pack_examples import SLUGS  # noqa: E402

DOCS = os.path.join(ROOT, "docs")
errors = []


def rel(p):
    return os.path.relpath(p, ROOT)


def read(p):
    return open(p, "rb").read()


def unix(b):
    return b.replace(b"\r\n", b"\n")


def walk(top, *ext):
    return sorted(os.path.join(d, f) for d, _, fs in os.walk(top) for f in fs if f.endswith(ext))


linked = set()

for page in [*walk(DOCS, ".md"), os.path.join(ROOT, "README.md")]:
    text = re.sub(r"```.*?```", "", open(page, encoding="utf-8").read(), flags=re.S)

    for target in re.findall(r"\]\(([^)\s]+)\)", text) + re.findall(
        r'(?:src|href)="([^"]+)"', text
    ):
        target = target.split("#")[0]

        if not target or re.match(r"[a-z]+:", target):
            continue

        path = os.path.normpath(os.path.join(os.path.dirname(page), target))
        linked.add(path)

        if not os.path.exists(path) and not path.endswith(".mp4"):  # added by docs.yml
            errors.append(f"{rel(page)}: broken link {target}")

for f in walk(DOCS, ".ghx", ".ghz", ".3dm", ".zip"):
    if f not in linked:
        errors.append(f"{rel(f)}: no page links to it")

# Grasshopper 2 opens a file without display settings with the preview off, and Rhino stays empty.
# "Save small" keeps them.
for f in walk(DOCS, ".ghz"):
    with zipfile.ZipFile(f) as z:
        extra = [
            n for n in z.namelist() if n not in ("version", "Document.root", "Requirements.root")
        ]
        document = z.read("Document.root")

    preview = re.search(
        rb"\x07Display\xff{4}.{0,80}?\x07Enabled\xff{4}\x01\x00\x00\x00(.)", document[:2000], re.S
    )

    if not preview:
        errors.append(
            f"{rel(f)}: no display settings, Rhino would stay empty. Save it in Grasshopper 2 with 'Save small'"
        )
    elif preview.group(1) != b"\x01":
        errors.append(f"{rel(f)}: the preview is off, switch it on (the eye) and save again")

    if extra:
        errors.append(
            f"{rel(f)}: pictures or undo data inside ({', '.join(extra)}), save it with 'Save small'"
        )

    if re.search(rb"(?i)[a-z]:\\+users\\|/home/", document):
        errors.append(f"{rel(f)}: a private path inside")

# Every definition lies inside the page, no component on another or on a wire
# (tools/docs/align_grasshopper.py puts them in columns).
for f in walk(DOCS, ".ghx", ".ghz"):
    errors += [
        f"{rel(f)}: {fault}, run tools/docs/align_grasshopper.py"
        for fault in align_grasshopper.faults(align_grasshopper.read(f))
    ]

errors += ghx_version.faults()

files = os.path.join(DOCS, "components", "files")

for gh in (1, 2):
    name, wanted = f"opennestexamplesgh{gh}.zip", pack_grasshopper_examples.contents(gh)

    with zipfile.ZipFile(os.path.join(files, name)) as z:
        packed = {n: z.read(n) for n in z.namelist()}

    for n in sorted(wanted.keys() | packed.keys()):
        if unix(wanted.get(n, b"")) != unix(packed.get(n, b"")):
            errors.append(
                f"{name}: {n} is out of date, run tools/docs/pack_grasshopper_examples.py"
            )

source, classes = {}, {}

for f in walk(os.path.join(ROOT, "src", "api", "dotnet"), ".cs") + walk(
    os.path.join(ROOT, "src", "api", "grasshopper1"), ".cs"
):
    text = open(f, encoding="utf-8-sig").read()

    for c in set(re.findall(r"class (\w+)", text)):
        classes[c] = classes.get(c, "") + text  # a partial class is in several files

    for g in re.findall(r'"\{?([0-9a-fA-F]{8}(?:-[0-9a-fA-F]{4}){3}-[0-9a-fA-F]{12})\}?"', text):
        source.setdefault(g.lower(), text)

for f in walk(files, ".ghx"):
    for o in (c for c in ET.parse(f).getroot().iter("chunk") if c.get("name") == "Object"):

        def get(c, n):
            return next((i.text for i in c.findall("./items/item") if i.get("name") == n), "")

        if get(o, "Lib") != "69663e7d-f412-4b90-ba83-520c906eaeec":
            continue

        name, text = get(o, "Name"), source.get(get(o, "GUID").lower())

        if text is None:
            errors.append(f"{rel(f)}: {name} is not in the source any more")
            continue

        text += "".join(
            classes.get(b, "") for b in re.findall(r"class \w+ : (\w+)", text)
        )  # inputs of a shared base class

        if "GrainInputs." in text:  # inputs that several components share
            text += classes["GrainInputs"]

        if name.startswith(("NestOptions", "OpenNest")):  # inputs built from the shared option code
            text += (
                '"Options"'
                + open(
                    os.path.join(ROOT, "src/api/grasshopper1/components/nest_options_catalog.cs"),
                    encoding="utf-8-sig",
                ).read()
            )

        # inputs are bound by position, so an old spelling ("tolerabce") still loads
        for p in (c for c in o.iter("chunk") if c.get("name") in ("param_input", "InputParam")):
            if f'"{get(p, "Name")}"' not in text and not re.match(
                r"(Attributes|Geometry|tolerabce$)", get(p, "Name")
            ):
                errors.append(f"{rel(f)}: {name} has an unknown input {get(p, 'Name')}")

main = {"cpp": "main.cpp", "csharp": "Program.cs"}

for lang, src in main.items():
    base, out = (
        os.path.join(ROOT, "examples", "downloads", lang),
        os.path.join(DOCS, "api", lang, "downloads"),
    )

    for slug in sorted(d for d in os.listdir(base) if d in SLUGS):
        path = os.path.join(out, slug + ".zip")

        if not os.path.exists(path):
            errors.append(f"{rel(path)}: missing, run tools/docs/pack_examples.py")
            continue

        with zipfile.ZipFile(path) as z:
            for n in z.namelist():
                if z.read(n) != read(
                    os.path.join(
                        base,
                        slug if n == src else "../_data" if n in DATA.get(slug, []) else "_shared",
                        n,
                    )
                ):
                    errors.append(
                        f"{rel(path)}: {n} is out of date, run tools/docs/pack_examples.py"
                    )

readme = open(os.path.join(ROOT, "README.md"), encoding="utf-8").read()

for hello in walk(os.path.join(ROOT, "examples", "hello"), "hello.py", "hello.cs", "hello.cpp"):
    if (
        os.path.dirname(hello).endswith("hello")
        and open(hello, encoding="utf-8").read().strip() not in readme
    ):
        errors.append(f"README.md: the code differs from {rel(hello)}")

# the package server refuses the whole release for one keyword with a space
for system in ("win", "mac"):
    path = os.path.join(ROOT, "grasshopper_plugin", f"opennest_{system}", "manifest.yml")

    with open(path, encoding="utf-8") as f:
        keywords = re.findall(r"^- (.*)$", f.read().split("\nkeywords:")[1], re.M)

    errors += [
        f"{rel(path)}: keyword '{k}' may only have letters, numbers, - and _"
        for k in keywords
        if not re.fullmatch(r"(guid:)?[\w-]+", k, re.A)
    ]

faults, _, old_photos = check_players.check()
errors += faults

if old_photos:
    print(check_players.note(old_photos))

print("\n".join("ERROR  " + e for e in errors) or "docs check passed")
sys.exit(bool(errors))
