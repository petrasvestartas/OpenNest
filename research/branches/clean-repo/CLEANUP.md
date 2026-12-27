# Clean-up of the repositories: inventory, move of the sources, open decisions

Inventory and reasons, written on eba71f86. The present state, the recipe with the present branches and the open decisions: [RESULT.md](RESULT.md).

## Tree before and after

```text
before                               after
src/                                 src/
  opennest_cpp/ (src, tests, ..)       cpp/                everything that calculates
  opennest_core/                         core/
  nest_physics_cpp/                      nfp/              capi, worker, tests, tools, bench
  nest_constructive_cpp/                 collision/
  nest_spectral_cpp/ (third_party)       constructive/
  opennest_job/                          packing_3d/
  opennest_2/ (grasshopper,              command_line/
    nest_lib, nest_rhino_lib)            third_party/      clipper2, pocketfft
  opennest_net/                        api/                everything that calls it
  opennest_commands/                     cpp/              opennest.hpp
  opennest_gh2/                          dotnet/           nest_lib, nest_rhino_lib, opennest_net
  opennest_console/                      grasshopper1/     components, Properties, Resources, opennest_2.csproj
  Directory.Build.props                  grasshopper2/
mcp/                                     rhino_command/
examples/cpp_console/opennest.hpp        console/
overrides/                               mcp/
icons/ (8x, SVG, ai, 3dm, dwg)       docs/_theme/          was overrides/
tools/ (27 files beside 9 folders)   icons/                3 SVG that are nowhere else, and the drawings
research/                            tools/                run_tests, release, check_docs, check_chain, .. ; docs/ makes the website's content
                                     research/solvers/     how each solver works, word for word from the long readmes
```

Differences from the target tree in the order, with the reason:
- `src/opennest_cpp/src` went straight into `nfp/`, not `nfp/src/`: no other solver has a folder src, and the includes change anyway.
- `components/` in grasshopper1, as in grasshopper2. `EngineGate.cs` is in dotnet/nest_lib: the library for programs without Rhino uses it too.
- `Directory.Build.props` is in src/api, it is for C# only. So src has two folders and one readme.
- mcp moved: PyPI trusts the workflow name mcp.yml, not the folder; uvx and the plugin repository use the PyPI name. Only `subfolder` in
  server.json changes, and the registry takes it with the next version of the server.

## Verdict for every group

| Files | Used by | Verdict |
|---|---|---|
| src: engines, core, plug-ins | all builds | moved, see above |
| src/opennest_console | nothing: no test, workflow, page | moved as ordered; delete, see decisions |
| src/opennest_cpp/tools/parity_diff.py | nothing; compares with a program that is gone | deleted |
| src/opennest_cpp/out | RESEARCH_NOTES.md | kept |
| opennest_2.csproj.user | nothing | deleted |
| Resources/bold, regular, regularCurves.xml, twice | both resource files | stored once, embedded in both as before |
| tools/bench3dm: fm3_job, fm3_tests, instance_to_external_nester, render_png | nothing | deleted |
| tools/bench3dm: groupfill_nfp, tidy_bench | named in group_fill.hpp; useful | kept |
| tools/bench3dm/merge_group_cache | nothing | deleted |
| tools/nest_geo_harness | by hand; not in run_tests.py | repaired, in `run_tests.py --full` |
| tools/gen_*, pack_*, derive_ghx, ghx_version, gh2_file, align_grasshopper, check_players, test_players, players/ | the website | moved to tools/docs |
| tools/run_tests, release, check_docs, check_chain | workflows, release | kept |
| tools/docs_hooks, download_stats | mkdocs, front page of the website | moved to tools/docs |
| tools/opennest_job_check, opennest_job_defects | tests of the command-line program | moved to src/cpp/command_line/tests |
| tools/bake_engraving_font | makes a source file of nfp | moved to src/cpp/nfp/tools |
| icons/8x | nothing | deleted |
| icons/SVG, 24 of 27 | the same files as docs/assets/icons | deleted, gen_players.py reads the others |
| icons/opennest_icons.ai, .3dm, .dwg | nothing | owner decides |
| overrides/ | mkdocs.yml | moved to docs/_theme |
| .gitignore, five | git | two merged into the one in the root; 95 to 47 lines |
| readmes of the solvers | comments in the C++ name them | texts to research/solvers, short readmes instead |
| DEVELOPING.md | links, publish.yml | 371 to 170 lines, all headings and numbers of sections kept |
| CHANGELOG.md | publish.yml writes into it | kept in one file |
| LICENSE, CREDITS, research, RESEARCH_NOTES | - | not touched |

## What breaks outside

- **Links to source files on GitHub** in forum posts or old pages: everything below the old `src/<name>/`, `mcp/` and
  `examples/cpp_console/opennest.hpp`. All links in the website, both repositories and the plugin repository are corrected or were not affected.
  Links with a tag or a commit in them keep working. Website addresses do not change.
- **Example downloads that somebody has already**: the C++ ones fetch `main` (GIT_TAG main), the C# ones clone it, and both look in the old
  folders. They stop building after the move; a new download works. Recommendation: accept it, and let future downloads fetch a release tag.
- compas_nest is not affected until its submodule is updated; its commit "OpenNest has its sources in .." belongs in the same commit as the update.
- MCP registry: the folder in server.json is new with the next version of the server.

## compas_nest

Ruff, Pyright, docstrings (numpy) and the tasks are those of COMPAS 3 already; `ruff check` and `ruff format --check` find nothing. New: `.editorconfig`,
a readme of 37 lines instead of 70 (install, one example, link to the documentation), the paths of the moved OpenNest. Nothing to delete.
Waiting there: kerf-grain (CMakeLists.txt, src/_nfp_nest.cpp) and timber-arch (no common files).
