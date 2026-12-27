# tools/docs

Makes the pictures, example pages, downloads and interactive examples of the website. The results are committed.

| Change | Run |
|---|---|
| example under `examples/downloads` | `gen_example_docs.py` (pages for C++ and C#), `pack_examples.py` (downloads) |
| Grasshopper example | `ghx_version.py`, `align_grasshopper.py`, `pack_grasshopper_examples.py`; `derive_ghx.py` writes the examples made by script |
| figures in `docs/_figures` | `gen_figures.py --libs FOLDER_WITH_THE_LIBRARIES` (needs shapely) |
| pictures of the home page | `gen_home_pictures.py` |
| picture of the order of parts | `gen_order_picture.py NFP_LIB` |
| numbers, chart and map of the home page | `download_stats.py LIST.csv` (the list is not public) |
| talks of the MCP page | `gen_mcp_sessions.py` |
| interactive examples | `gen_players.py`, see [players](players/README.md) |
| a solver, for the live examples | `tools/web/wasm.sh` (needs Emscripten), then `tools/web/check.py`, which compares with the native solvers |

At the end: `python tools/check_docs.py`, then `mkdocs build --strict`.

- **Every page:** title, one sentence, one picture, then closed rows (`## Inputs { .fold }`) and the example files. `tools/docs/hooks.py` makes the rows and
  keeps the addresses of joined pages.
- **Grasshopper files** saved in Rhino 9 make Rhino 8 ask a question about each one. `ghx_version.py` writes the version 1.0.0008 into them.
- **Live solvers:** `docs/javascripts/wasm/`, about 1 MB each, loaded when a reader presses Run. Pages call `OpenNestLive.nest({...})`, described at the top of
  `docs/javascripts/opennest_live.js`.
- **Figures of the solver pages** are drawn by `docs/javascripts/solver_figures*.js`. `node tools/web/figures.mjs` and `python tools/web/compare.py` make
  the stored results, `node tools/web/stills.mjs` the snippets `docs/_figures/solver_*.html`. `python tools/web/test_figures.py --site site --live` tries them all.
