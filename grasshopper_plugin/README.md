# grasshopper_plugin

The manifest and icon of the packages for the Rhino Package Manager, for Windows and Mac. `.github/workflows/publish.yml` builds the packages; they are
in the [releases](https://github.com/petrasvestartas/OpenNest/releases), not here. The version in `opennest_win/manifest.yml` is the one that counts.

When you edit a `manifest.yml`:

- Keep the ids under `keywords:`. Grasshopper finds a missing plug-in only by them, and `yak build` does not add them.
- Use ASCII only, also in comments.
- Do not write `version:` followed by a number a second time, also not in a comment: the release replaces every such place.

How the packages are built and checked: [DEVELOPING.md](../DEVELOPING.md#7-how-publishing-works)
