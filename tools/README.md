# Tools

| File or folder | What it does |
|---|---|
| `run_tests.py` | builds the solvers and runs all tests; `--full` before a release |
| `check_docs.py` | links, pictures, downloads and texts of the website and the readmes |
| `check_files.py` | texts for developers name files that exist, no source file is too long |
| `format_code.py` | formats C++, C# and Python; `--check` only looks |
| `release.py`, `check_chain.py` | state of all packages, and whether each follows the last release |
| `api_test/` | C++, C# and Python: the same functions, the same options, the same layouts |
| `plugin_test/`, `gh2_test/` | plug-ins without Rhino: older files keep working, Grasshopper 2 has the inputs of Grasshopper 1 |
| `nest_geo_harness/` | the C# geometry that prepares curves for the solvers |
| `validation/` | checks a layout without the solvers: overlap, spacing, margin, rotations, missing parts; `cut_sim.py` cuts it in the computer |
| [`bench3dm/`](bench3dm/README.md) | measures whether a change makes a solver better |
| `docs/` | makes the pictures, examples and numbers of the website |
| `web/` | the solvers for the browser (WebAssembly) and the figures of the solver pages |

```bash
python tools/run_tests.py --list      # names of the tests
python tools/run_tests.py             # quick set
```

A test of one solver lies beside it: `src/cpp/<solver>/tests`, `tools` or `bench`.

## Website

The scripts of `docs/` make its pictures, examples and downloads; the results are committed.

| Change | Run |
|---|---|
| example under `examples/downloads` | `gen_example_docs.py` (pages for C++ and C#), `pack_examples.py` (downloads) |
| Grasshopper example | `ghx_version.py`, `align_grasshopper.py`, `pack_grasshopper_examples.py`; `derive_ghx.py` writes the examples made by script |
| figures in `docs/_figures` | `gen_figures.py --libs FOLDER_WITH_THE_LIBRARIES` (needs shapely) |
| pictures of the home page | `gen_home_pictures.py` |
| picture of the order of parts | `gen_order_picture.py NFP_LIB` |
| numbers, chart and map of the home page | `download_stats.py LIST.csv` (the list is not public) |
| talks of the MCP page | `gen_mcp_sessions.py` |
| interactive examples | `gen_players.py`, see [players](docs/players/README.md) |
| a solver, for the live examples | `tools/web/wasm.sh` (needs Emscripten), then `tools/web/check.py`, which compares with the native solvers |


At the end: `python tools/check_docs.py`, then `mkdocs build --strict`.
