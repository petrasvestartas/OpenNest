#!/usr/bin/env python3
"""Write the example pages docs/api/{cpp,csharp}/*.md from the sources in examples/downloads.

Run from the repo root:  python tools/docs/gen_example_docs.py
"""

import os

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

# language -> source of an example
SOURCES = {"cpp": "main.cpp", "csharp": "Program.cs"}

# The other examples in examples/downloads have no page: they show single C functions and are tests.
# name -> title and one sentence
PAGES = {
    "18_fabrication": (
        "Kerf and fabrication",
        "The timber plates of the Annen arch: room for the tool, its path and a check before cutting.",
    ),
    "17_timber_plates": (
        "Timber plates",
        "An arch and a folding: the plates laid flat, nested, and back in their places.",
    ),
    "14_all_solvers": (
        "All solvers with one class",
        "Distance, holes, rotation limits and order, the same for all three solvers.",
    ),
    "16_offcuts": (
        "Offcuts, rest and report",
        "What is left of a sheet becomes the first sheet of the next job.",
    ),
    "03_live": (
        "Live animation",
        "Read the best layout while the solver runs on another thread, then stop it.",
    ),
    "11_nest_3d": ("3D nesting", "Pack meshes into a box."),
}

# what stands between the sentence and the download
PICTURES = {
    "18_fabrication": """<figure class="shot pair" markdown>
[![Drawing: an arch of timber plates, 16 of them black](../img/timber_arch_model.webp)](../img/timber_arch_model.webp){ target=_blank }
[![Drawing of the nest: 16 black plates on two sheets, the path of the tool in pink](../img/fabrication.svg)](../img/fabrication.svg){ target=_blank }
</figure>

The tool is 16 mm wide and cuts upright, around the widest outline of a plate. The slanted edges are a second cut.

The path is the middle of the cut: set the kerf offset of your cutting software to 0. The [check](../../components/check.md) names the inside corners that a round tool cannot reach. It is geometry only, so make a test cut first.

Research: IBOIS, EPFL ([Annen](https://www.epfl.ch/labs/ibois/techtransfers/ongoing-projects/annen-head-office/)).
""",
    "17_timber_plates": """<figure class="shot pair" markdown>
[![Drawing: an arch of timber plates, 16 of them black](../img/timber_arch_model.webp)](../img/timber_arch_model.webp){ target=_blank }
[![The nest that the example writes: 16 plates on two sheets](../img/timber_arch_nest.webp)](../img/timber_arch_nest.webp){ target=_blank }
[![The nest that the example writes: 20 plates of the folding on two sheets](../img/timber_folding_nest.webp)](../img/timber_folding_nest.webp){ target=_blank }
</figure>

The edges are slanted by up to 58 degrees. Cut upright along the outline they are too large; a tool that leans needs more spacing.

Research: IBOIS, EPFL ([Annen](https://www.epfl.ch/labs/ibois/techtransfers/ongoing-projects/annen-head-office/)).
""",
}


def source(lang, name):
    return os.path.join(ROOT, "examples", "downloads", lang, name, SOURCES[lang])


def page(lang, name):
    title, sentence = PAGES[name]

    with open(source(lang, name), encoding="utf-8") as f:
        code = f.read().rstrip()

    parts = [f"# {title}", sentence]

    if name in PICTURES:
        parts.append(PICTURES[name].rstrip())

    parts.append(
        f"[Download `{name}.zip`](downloads/{name}.zip): Windows `run.bat`, macOS and Linux `./run.command`."
    )
    parts.append(f"```{lang}\n{code}\n```")

    return "\n\n".join(parts) + "\n"


def main():
    for lang in SOURCES:
        for name in PAGES:
            if not os.path.exists(source(lang, name)):
                continue

            out = os.path.join(ROOT, "docs", "api", lang, name + ".md")

            with open(out, "w", encoding="utf-8", newline="\n") as f:
                f.write(page(lang, name))

            print(os.path.relpath(out, ROOT))


if __name__ == "__main__":
    main()
