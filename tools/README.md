# Tools

| File or folder | What it does |
|---|---|
| `run_tests.py` | builds the solvers and runs all tests; `--full` before a release |
| `check_docs.py` | links, pictures, downloads and texts of the website and the readmes |
| `release.py`, `check_chain.py` | state of all packages, and whether each follows the last release |
| `api_test/` | C++, C# and Python: the same functions, the same options, the same layouts |
| `plugin_test/`, `gh2_test/` | plug-ins without Rhino: older files keep working, Grasshopper 2 has the inputs of Grasshopper 1 |
| `nest_geo_harness/` | the C# geometry that prepares curves for the solvers |
| `validation/` | checks a layout without the solvers: overlap, spacing, margin, rotations, missing parts; `cut_sim.py` cuts it in the computer |
| [`bench3dm/`](bench3dm/README.md) | measures whether a change makes a solver better |
| [`docs/`](docs/README.md) | makes the pictures, examples and numbers of the website |
| `web/` | the solvers for the browser (WebAssembly) and the figures of the solver pages |

```bash
python tools/run_tests.py --list      # names of the tests
python tools/run_tests.py             # quick set
```

A test of one solver lies beside it: `src/cpp/<solver>/tests`, `tools` or `bench`.
