# Plan for the forum complaints

Order: how often, and how much it stops people. See [REPORT.md](REPORT.md).

| # | Fix | Topics | State | How tested |
| --- | --- | --- | --- | --- |
| 1 | Geometry (Surfaces) from older files | [225628](https://discourse.mcneel.com/t/225628) | done | `tools/plugin_test`: four components from old example files |
| 2 | Solver library with COFF loading | [223173](https://discourse.mcneel.com/t/223173) [220483](https://discourse.mcneel.com/t/220483) [166450](https://discourse.mcneel.com/t/166450) | done, .NET only | `tools/plugin_test`: plug-in loaded from memory |
| 3 | Show why a solve failed, count parts left out | [223173](https://discourse.mcneel.com/t/223173) [220483](https://discourse.mcneel.com/t/220483) [215881](https://discourse.mcneel.com/t/215881) [197632](https://discourse.mcneel.com/t/197632) | done | `tools/plugin_test`: the texts. Display in the component: compiled only |
| 4 | Leave out unusable outlines and name them; curved sheets; circles and extrusions | [215804](https://discourse.mcneel.com/t/215804) [210283](https://discourse.mcneel.com/t/210283) [210604](https://discourse.mcneel.com/t/210604) [179869](https://discourse.mcneel.com/t/179869) [174261](https://discourse.mcneel.com/t/174261) | done | Text of the message tested, geometry compiled only |
| 5 | Unroll, Project, Rhino Objects | [108685](https://discourse.mcneel.com/t/108685) [180449](https://discourse.mcneel.com/t/180449) [151982](https://discourse.mcneel.com/t/151982) [197791](https://discourse.mcneel.com/t/197791) | done | Compiled only |
| 6 | No open document | [136434](https://discourse.mcneel.com/t/136434) [139306](https://discourse.mcneel.com/t/139306) [198512](https://discourse.mcneel.com/t/198512) | done | Compiled only |
| 7 | Docs page *Common problems* | [225940](https://discourse.mcneel.com/t/225940) [223887](https://discourse.mcneel.com/t/223887) and themes 1, 4, 6 | done | `mkdocs build --strict`, `tools/check_docs.py` |
| 8 | Solver stops at the first sheet without a part | [174474](https://discourse.mcneel.com/t/174474) [123926](https://discourse.mcneel.com/t/123926) | done | `src/opennest_cpp/tests/mixed_sheets_test.py`: three modes, Input Order, sheet holes, 3000 small sheets |

## To check in Rhino before a release

1. Open a definition of an older release with Geometry (Surfaces): no error.
2. Tick COFF loading in Rhino 8, restart, run all three solvers.
3. Sheets with a circle, with an open polyline and with an empty item: one warning each, and a nest.
4. Geometry with an empty item, a point-like curve and a closed solid in a list of good outlines.
5. OpenNest1 with a circle, a rectangle parameter and an extrusion.
6. Unroll with a surface and text but no points; Rhino Objects with a circle only and with a deleted object.

## Decisions for the owner

- Copies on Sheets: keep 100 when empty, or 1 as on Sheets (Surfaces)? Changes saved definitions.
- Rhino on .NET Framework with COFF loading: a message only, or a fix as well?
- Flat lists: keep the sorted order, or give parts back in the order supplied? Changes saved definitions.
