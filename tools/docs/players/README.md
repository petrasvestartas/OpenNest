# Interactive examples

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
