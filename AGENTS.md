# Project naming

Use OpenNest naming for maintained project source, namespaces, targets,
filenames, interfaces, UI text, documentation, and future generated outputs.
Apply naming changes incrementally and update build scripts, imports, and
references together. Verify the affected build or workflow after migration.

# Where code goes

Solver, geometry and packing logic goes in C++. C# and Python only convert data
and provide the interface: Grasshopper components, Rhino commands, drawing,
baking, and the compas_nest bindings.

- Shared geometry and layout helpers live in `src/opennest_core`, behind the
  append-only C ABI `on_core_capi.h`. It is compiled into `nfp_nest`, so there
  is no extra library to ship. Do not remove or change an existing entry point.
- Keep Rhino types out of C++. The interface layer converts to plain arrays.
- Do not copy an algorithm between Grasshopper 1, Grasshopper 2 and the Rhino
  command. Call the core from all of them.
- When moving code from C# or Python, compare old and new output first, on
  ordinary and degenerate input. Then add the piece to `src/opennest_core/tests/core_test.py`, which checks
  the core against rules and stored results.

# Provenance

Keep third-party binaries, required notices, original-source attribution, and
immutable verification records identifiable in the separate reference archive.
Do not rewrite historical evidence or imply that renaming changes provenance.
Keep reference-only paths out of portable production code and user interfaces.

Prioritize the native C++ solver and the complete five-sheet benchmark before
Grasshopper and UI work. Preserve unrelated local changes.

# Release

Publishing OpenNest, compas_nest, the MCP server, the plugins and the websites, and keeping the API the same in all languages:
follow `.agents/skills/release/SKILL.md`. State of all packages: `python tools/release.py status`.
