# C# / Python backend audit

Rule being applied: solver, geometry and packing logic lives in C++; C# and Python
convert data and provide the interface.

Baseline: branch `opennest-naming` at c018675. Lines are whole files, comments included.

| Tree | Lines |
|---|---|
| `src/opennest_2` (GH1 plug-in and shared backend) | 34 911 |
| `src/opennest_gh2` (GH2 plug-in) | 4 053 |
| `src/opennest_commands` (Rhino command) | 593 |
| `src/opennest_console` (Rhino-free demo) | 462 |
| `tools/*.py` | 10 376 |
| `compas_nest` Python | 1 496 |

Classes: **native** (C++ already does it, C# only calls), **dead** (no caller),
**duplicate** (same logic twice), **port** (move to C++), **stays** (RhinoCommon,
Grasshopper, UI, drawing, web).

## 1. Solvers

| Piece | Lines | Called by | C++ equivalent | Class |
|---|---|---|---|---|
| `nest_lib/Nest/SvgNest.cs` | 855 | `Config` (parameters) and `cleanPolygon2`/`svgToClipper` (Simplify) only | `NestingEngine`, `NestConfig` | dead, except those three |
| `nest_lib/Nest/GeometryUtil.cs` | 1455 | dead SvgNest code | `GeometryUtil.cpp` | dead |
| `nest_lib/Nest/NestingContext.cs` | 142 | `rhino_nesting_context`; `init()` offsets every part into `partsLocal`, which nobody reads | `NestingContext.cpp` | dead work; the id assignment is live |
| `Background.cs`, `D3.cs` | 189 | nothing live | - | dead |
| `Simplify.cs` | 143 | Simplify components, dead SvgNest code | `Simplify.h` | port, then dead |
| `NFP.cs`, `SvgPoint.cs`, `Extensions.cs`, `SvgNestConfig.cs` | 335 | marshalling data model of `rhino_example` | - | stays until the flatten step moves |
| `nest_lib/Clipper/clipper.cs`, `clipper_util.cs` | 4973 | Simplify components | vendored Clipper2 | port callers, then dead |
| `NfpNestWrapper`, `NestPhysicsWrapper`, `NestSpectralWrapper`, `NestConstructiveWrapper` | 376 | components | - | native (P/Invoke) |

## 2. Shared geometry

| Piece | Lines | Called by | C++ equivalent | Class |
|---|---|---|---|---|
| `nest_rhino_lib/polygon_offset.cs` (ring offset, grid, fillet budget) | 154 | `nest_geo`, `nest_sheets` | near: `nfp_offset_polygon` (mitre only) | port |
| `nest_rhino_lib/Text/Util/Clipper.cs` | 4842 | `polygon_offset`, uncalled helpers in `ToRhino` | vendored Clipper2 | port caller, then dead |
| `nest_rhino_lib/curve_sampling.cs` (chord counts, RDP, escape scan) | 488 | `nest_geo` | none | port; two functions evaluate a Rhino curve through a callback |
| `nest_geo.convex_hull`, `poly_area` | 40 | `nest_geo` | none exported | port |
| `nest_rhino_lib/polylabel.cs` | 331 | nest components (sheet numbers) | none | duplicate + port |
| `secondary_components/InscribeCircle.cs`, algorithm part | 290 | GH1 and GH2 Inscribed Circle | none | duplicate of the row above |
| `PCA.cs`, algorithm part | 220 | GH1 PCA | none | port |
| `SecondaryComponents.cs` `PcaComponent`, algorithm part | 150 | GH2 PCA | none | duplicate of the row above |
| `nest_rhino_lib/ConvexHull/*` (MIConvexHull) | 3 300 | PCA (hull); Triangulation/Voronoi/`ConvexHull2D` have no caller | none | port the hull use, then dead |
| `component_simplify.cs`, algorithm part | 180 | GH1 Simplify | parts of it in `NestingEngine` | port |
| `RemainingComponents.cs` `SimplifyComponent`, algorithm part | 110 | GH2 Simplify | - | duplicate of the row above |
| `NpRun.NonRectFrameKeepouts` + helpers (`component_nest.cs`) | 115 | collision solver, constructive solver input | none | port |
| `nest_rhino_lib/sort_2d/sort_by_closed_curves.cs` | 419 | `nest_geo.sort_groups` (Geometry (Rhino), GH1 and GH2) | none | stays: curve containment, closest points and reversal are RhinoCommon |
| `DuplicateRemover.cs` | 404 | nothing | - | dead |

## 3. Packing and layout

| Piece | Lines | Called by | C++ equivalent | Class |
|---|---|---|---|---|
| `nest_rhino_lib/BinPacking2/*` | 1 220 | Box Packing GH1 and GH2 | none | port |
| `BinPacking.cs` / `BinPackingComponent`, box conversion | 130 + 95 | - | - | duplicate; uses `Box`/`Transform`, stays |
| `nest_sheets` constructor, row/column layout | 60 | every sheet source | none | port |
| `Pack_Component.cs` / GH2 `PackComponent` | 221 / 70 | - | `nfp_pack` is a different layout | stays: every step asks Rhino for the bounding box of transformed geometry |
| `RegionSlits.cs` `Slab` | 250 | GH1; GH2 reuses it | none | stays, except the 90-line cut-side decision (port) |
| Sheet auto-copy count, overflow row, batch merge | 150, in `component_nest.cs`, `component_nest1.cs`, `component_nest2.cs`, `OpenNestCommand.cs` | - | none | duplicate, port last (merge points) |

## 4. Orchestration

| Piece | Lines | Note | Class |
|---|---|---|---|
| `rhino_example*.cs`, `rhino_nesting_context.cs` | 645 | flatten, normalise sheets, rotate-about-origin to rotate-about-first-vertex | port last |
| `component_nest.cs` `NpRun` | 700 | flatten, solve, assemble; Rhino types interleaved | port last |
| `component_nest1.cs` multi-start sweep, `component_nest2.cs` batch loop | 250 | being changed on the input-order branch | port last |
| `ConstructiveRun.cs` | 116 | flatten and validate | port with the above |

## 5. Interface code that stays

- Component classes, attributes, option catalogue, preview, icons, upgraders.
- `rhino_conversions.cs`, `nest_geo.cs` conversion part, `curve_explode.cs`, `nest_geo_util.cs`:
  Brep/Mesh/Curve to polylines, document attributes, baking. RhinoCommon has no C++ counterpart
  outside the Rhino C++ SDK, which would tie the library to Rhino.
- `Unroll`, `ProjectPolyline`, `BBoxEdges`, `RhinoObjects`, `TransformGuid`, `Text`: RhinoCommon calls.
  `Unroll.transformThem`, `SortGuidsByPlanarCurves` and `BrepLoops` exist in both GH1 and GH2; these are
  C#-to-C# duplicates that GH2 can drop by calling `opennest_2`.
- `AttributeMatch.cs` / `NestGh2Attr`: Grasshopper data-tree paths, different types in GH1 and GH2.
- `OpenNestCommand.cs`: selection, layers, baking.
- `opennest_console`: demo of the C ABI from C#; SVG reader/writer and ring flattening only.

## 6. Outside C#

- `opennest_job`: C++ already.
- `opennest_service`: Rust web service that starts `opennest_job`; web page in JavaScript. Serving, stays.
- `tools/bench3dm`: offline research and validation. `sheetcover_*.py` holds layout-improvement
  experiments with no product caller; anything promoted to the product must be rewritten in C++.
  `rhino_sampling.py` mirrors `curve_sampling.cs` (660 lines) and can call the C ABI once ported.

## 7. compas_nest

The three nanobind modules are thin. Python logic with a C++ equivalent:

| File | Lines | C++ |
|---|---|---|
| `pack.py` | 82 | `nfp_pack` |
| `offset.py` | 122 | `nfp_offset_polygon` |
| `text.py` | 141 | `nfp_text_to_polylines` |
| `nfp.py`, `collision.py`, `result.py`, `datastructures.py`, `viewer.py` | 1 066 | interface: threads, COMPAS data types, export. Stays |

## 8. Design

- New folder `src/opennest_core/`: C++17, no Rhino types, C ABI prefix `on_`, append-only.
- Compiled into the existing `nfp_nest` library, which already hosts the pack, offset and text helpers and
  links Clipper2. No new library to build, sign, copy or resolve on Windows and macOS.
- Plain arrays in and out. Variable-size results use caller buffers: the function returns the count, or the
  negated required count when the buffer is too small.
- Built with floating-point contraction off, so results match .NET's double arithmetic on every CPU.
- C# side: one P/Invoke class, `nest_lib/OpenNestCore/OpenNestCore.cs`.

## 9. Bugs and quirks in the existing C#

Behaviour is kept unless stated otherwise in the commit that ports the piece.

| Where | What |
|---|---|
| `InscribeCircle.Compute` | `(int)x * scale` truncates coordinates to whole units before scaling, so small outlines give a wrong or empty circle and `Tolerance` barely matters |
| `Polylabel` | returns two values for a zero-width outline; the caller reads a third and throws |
| `BinPacker` | shuffles with an unseeded `Random`: the same input can give different packings |
| `Pack_Component` | the tolerance input is overwritten with 3.14, so only the unrotated box is ever tried |
| `nest_sheets` constructor | an empty gap list throws before the default is applied |
| `nest_geo.identify_groups` | an inner loop is bounded by one ring's count but indexes another; the mesh case indexes vertices with the group index |
| `nest_geo.bake_with_transforms` | looks a group name up with `j` and adds it with `i` |
