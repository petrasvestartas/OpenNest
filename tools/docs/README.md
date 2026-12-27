# tools/docs

Makes the pictures, example pages, downloads and interactive examples of the website. The results are committed.

| Change | Run |
|---|---|
| example under `examples/downloads` | `gen_example_docs.py` (pages for C++ and C#), `pack_examples.py` (downloads) |
| Grasshopper example | `ghx_version.py`, `align_grasshopper.py`, `pack_grasshopper_examples.py`; `derive_ghx.py` writes the examples made by script |
| figures in `docs/_figures` | `gen_figures.py --libs FOLDER_WITH_THE_LIBRARIES` (needs shapely) |
| pictures of the home page | `gen_home_pictures.py` |
| talks of the MCP page | `gen_mcp_sessions.py` |
| interactive examples | `gen_players.py`, see below |
| a solver, for the live examples | `tools/web/wasm.sh` (needs Emscripten), then `tools/web/check.py`, which compares with the native solvers |

At the end: `python tools/check_docs.py`, then `mkdocs build --strict`.

- **Every page:** title, one sentence, one picture, then closed rows (`## Inputs { .fold }`) and the example files. `tools/docs_hooks.py` makes the rows and
  keeps the addresses of joined pages.
- **Grasshopper files** saved in Rhino 9 make Rhino 8 ask a question about each one. `ghx_version.py` writes the version 1.0.0008 into them.
- **Live solvers:** `docs/javascripts/wasm/`, about 1 MB each, loaded when a reader presses Run. Pages call `OpenNestLive.nest({...})`, described at the top of
  `docs/javascripts/opennest_live.js`.
- **Figures of the solver pages** are drawn by `docs/javascripts/solver_figures*.js`. `node tools/web/figures.mjs` and `python tools/web/compare.py` make
  the stored results, `node tools/web/stills.mjs` the snippets `docs/_figures/solver_*.html`. `python tools/web/test_figures.py --site site --live` tries them all.

## Interactive examples

`python tools/docs/gen_players.py [name ...] --libs <engines> --rhino <results>` reads the graph from the `.ghx` of the example and the
layouts from results of Rhino, checks every layout for overlap, gap and edge distance, and writes
`docs/assets/players/<name>.json` and `docs/_figures/player_<name>.html`. Both are committed. A page includes one with
`--8<-- "player_<name>.html"`.

- **Behaviour:** the finished definition with its result comes first; Play builds it in about seven seconds with a still camera, or the reader
  connects the wires. `data.apart` splits a file with several nests; the reader switches between them.
- **Steps and texts** are in `tools/docs/players/examples.py` and `examples_rhino.py`. The help on the inputs comes from the tables of the
  component pages, so run the generator again after changing a table.
- **Results from Rhino** (not committed): `rhino_jobs.py` lists the files and the values to try, `dump.cs` holds the C# functions that
  set a value in an open definition and write every parameter to JSON. Call them from any Rhino plug-in once the solver has finished.
- **Needs** `compas_nest`, `shapely`, `rhino3dm`; `--pictures` (the still picture without JavaScript) also `playwright` and Chrome.
- **Components** are photos from Grasshopper 1, one per state (value, toggle, message). `tools/docs/players/photos.py` lists the photos a player
  needs and packs them into `docs/assets/players/<name>_gh1.webp`; positions and wires are the numbers of Grasshopper. Without photos a player draws simple boxes.
- **Grasshopper 2:** the `.ghz` has the same objects as the `.ghx`. `tools/docs/players/gh2.py` writes `<name>_gh2.json` and `.webp` from the photos and results
  of Grasshopper 2; the player loads them when a reader chooses it. Layouts are stored twice only where the two versions give another one.
- **Not screenshots:** the page draws the wires, grips and marks. A picture called a screenshot is a capture of the running program, only cropped or
  scaled. Allowed: a white canvas set in the program and results baked as black hatches. One repair for Grasshopper 1 under Wine: the picture tool paints
  the S-shaped wires (Wine draws them straight) and the left edge of the components (Wine leaves it out). No other change, no texts of our own.
- **Places:** `tools/docs/players/align.py` puts the components in columns: inputs, sheets and parts, options, solver, results. The places in the example file do not matter.
- **Pins:** `python tools/docs/check_players.py` compares the inputs and outputs of every example with the C# source. After a new pin: new photos.
- **Test:** `mkdocs build --strict -d site`, then `python tools/docs/test_players.py site`. It drags every wire, presses every Run and
  every value, with mouse and touch, light and dark.
