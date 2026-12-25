---
name: release
description: Publishes OpenNest and everything that follows from it, in the right order - Yak packages for Rhino, compas_nest on PyPI, the opennest-mcp server on PyPI and in the MCP registry, the plugin repository and the website. Use it to release, publish, bump a version, check whether all packages are up to date, or when an option is added or changed in one of the interfaces (C++, C#, Python, Grasshopper 1 and 2, Rhino command, MCP).
---

# Release

One release goes through all steps, on the same day. A step starts when the one before is complete.

| Step | Repository | Goes to | Version | Started by |
| --- | --- | --- | --- | --- |
| 1 | OpenNest | Yak: Rhino 8 and 9, Windows and Mac | counted up by the workflow | push to `main`, or `publish.yml` by hand |
| 2 | compas_nest | PyPI | git tag `vX.Y.Z` | push of `main` with the tag |
| 3 | OpenNest, folder `mcp/` | PyPI and MCP registry | git tag `mcp-vX.Y.Z` | push of the tag |
| 4 | opennest-mcp-plugin | stores of the assistants | updates itself every day | nothing to do, only look |
| 5 | OpenNest and compas_nest | websites | - | `docs.yml` |

Steps 2 to 4 are needed when `src/opennest_cpp`, `src/nest_physics_cpp`, `src/nest_constructive_cpp` or `src/opennest_core` changed.
Changes only in Grasshopper or Rhino need steps 1 and 5.

Where things stand: `python tools/release.py status`

## Before: the same in every language

The engines are C++ with a C interface that only grows. All others only pass values on:

| Interface | Place |
| --- | --- |
| C headers | `src/opennest_core/on_core_capi.h` and the C header of each solver in `src` |
| C++ helper | `examples/cpp_console/opennest.hpp` |
| C# class `Nesting` | `src/opennest_2/nest_lib/OpenNestCore/Nesting.cs` |
| Grasshopper 1, Grasshopper 2, Rhino command | `src/opennest_2`, `src/opennest_gh2`, `src/opennest_commands` |
| Python | compas_nest, `src/` |
| MCP server | `mcp/src/opennest_mcp` |

- A new option goes into all of them with the same name, default, unit and meaning of empty or 0. If one leaves it out, the change says why.
- Never rename, remove or reorder a public function, input or option. Add at the end. Old Grasshopper files must open without a message.
- Each input description says default, unit and what empty means. Change the page in `docs/` with it.

## 1 OpenNest

1. Write the changes for users under `## [Unreleased]`, the first heading of `CHANGELOG.md`. After a merge look at it: git likes to put new lines
   under the version that is already out.
2. `python tools/run_tests.py --full`: 0 failed. The C# projects build with 0 warnings. `python tools/check_docs.py`.
   `tools/plugin_test/compat.txt` lists what others rely on: GUIDs, names, inputs, outputs and public C# members. A line that is gone fails
   the test: put it back, as an overload if need be. Only when it is meant to go, and the changelog says so, write the list anew, and once
   after every release to take in the new lines: `plugin_test.py NFP PHYSICS CONSTRUCTIVE --write` in `tools/plugin_test`.
3. `python tools/release.py preflight`, then push to `main` with `[skip ci]` in the last commit message. Without it the push releases at once,
   as a minor version.
4. `[skip ci]` starts nothing, so start the tests by hand and wait until both are green. The Mac computers can keep you waiting for half an hour.
   ```
   gh workflow run test_package.yml --ref main
   gh workflow run examples.yml --ref main
   ```
5. Release. `patch` for repairs and speed, `minor` for new functions. Push nothing while it runs.
   ```
   gh workflow run publish.yml --ref main -f bump=patch
   python tools/release.py yak 2.110.0
   git pull --ff-only
   ```
   Look at Yak only with this script: a plain request made too early is kept for 12 hours without the missing packages.
6. Try the published package in Rhino: some example files in Grasshopper 1 and 2, and the Rhino command with each solver.

## 2 compas_nest

1. Move the submodule to the release: `git -C external/nest fetch origin main && git -C external/nest checkout FETCH_HEAD`.
2. Pass new options through the binding, with test and docs. Add `## [X.Y.Z] date` below `## Unreleased` in `CHANGELOG.md`.
3. Install it freshly, not as an editable install, and run all tests: `pytest tests`.
4. ```
   git tag vX.Y.Z
   git push --atomic origin HEAD:refs/heads/main vX.Y.Z
   ```
   Every push to `main` publishes, so never push without the tag, except with `[skip ci]`.
5. In OpenNest: `python tools/release.py pypi compas-nest X.Y.Z`.

## 3 opennest-mcp

1. The last command of step 2 must have ended: the list that pip and uv read is up to 10 minutes behind the upload.
2. `python tools/release.py mcp-version X.Y.Z A.B.C` with the new server version and the compas_nest of step 2 as the oldest one it takes.
3. New options go into the tools and `guide.md` of the server. `cd mcp && uv run --group dev pytest -q`.
4. Commit with `[skip ci]`, push, then:
   ```
   git tag mcp-vX.Y.Z
   git push origin mcp-vX.Y.Z
   gh workflow run mcp.yml --ref mcp-vX.Y.Z
   python tools/release.py pypi opennest-mcp X.Y.Z
   ```

## 4 and 5 Plugins and websites

- opennest-mcp-plugin updates itself every day. At once: `gh workflow run update.yml -R petrasvestartas/opennest-mcp-plugin`.
  Start it only when `python tools/release.py status` shows the new server version on PyPI, about 10 minutes after the upload: before, it finds
  nothing new and ends as success. Then check with `status` that the plugins start the new versions.
- `gh workflow run docs.yml --ref main` in OpenNest, the same with `-R petrasvestartas/compas_nest`. The page is new about half a minute after it.

## At the end

`python tools/release.py status`: every newest run is green and no line says BEHIND. The workflow `chain.yml` looks at the same every day.

## Never

- Two pushes while a release runs, or a second release with the same number: Yak and PyPI take every number once.
- Films, `.yak` packages, customer files, private paths, addresses or keys in a repository.
- Another author than the owner, or lines that name co-authors or tools.
