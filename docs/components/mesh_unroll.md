# Unroll Mesh

Lays a mesh flat in pieces without overlaps. Most edges fold, the others are cut. Curves on the mesh go along, flaps are added on request.

[![Screenshot of Rhino: a house with windows and a door, beside it its flat piece with flaps on a sheet](img/mesh_unroll/house_rhino.webp)](img/mesh_unroll/house_rhino.webp){ target=_blank }

The **Outlines** go to [Geometry](geometry.md) and from there to any solver. Fold lines, curves and labels travel with their piece as **Attributes**.

=== "Grasshopper 1"

    [![Screenshot of Grasshopper 1: a mesh and curves go into Unroll Mesh, its pieces with Sheets into OpenNestCollision](img/mesh_unroll/gh1_nest_canvas.webp)](img/mesh_unroll/gh1_nest_canvas.webp){ target=_blank }

=== "Grasshopper 2"

    [![Screenshot of Grasshopper 2: a mesh and curves go into Unroll Mesh, its pieces with Sheets into OpenNestCollision](img/mesh_unroll/gh2_nest_canvas.webp)](img/mesh_unroll/gh2_nest_canvas.webp){ target=_blank }

For surfaces that bend in one direction only, [Unroll](unroll.md) is more exact: it works on the surface itself.

## Ways to cut

**Straight strips**, `Shape` 1: along the edges of the mesh.

[![Screenshot of Rhino: a torus and its 28 straight strips on one sheet](img/mesh_unroll/strips_rhino.webp)](img/mesh_unroll/strips_rhino.webp){ target=_blank }

**Even stripes**, `Shape` 5: cut through the mesh, in the **Stripe Width** you ask for.

[![Screenshot of Rhino: a branching tube in even stripes, its 17 flat stripes with flaps on one sheet](img/mesh_unroll/stripes_rhino.webp)](img/mesh_unroll/stripes_rhino.webp){ target=_blank }

=== "Grasshopper 1"

    [![Screenshot of Grasshopper 1: a mesh and three sliders go into Unroll Mesh](img/mesh_unroll/gh1_canvas.webp)](img/mesh_unroll/gh1_canvas.webp){ target=_blank }

=== "Grasshopper 2"

    [![Screenshot of Grasshopper 2: a mesh and three sliders go into Unroll Mesh](img/mesh_unroll/gh2_canvas.webp)](img/mesh_unroll/gh2_canvas.webp){ target=_blank }

**One smooth piece**, `Shape` 6: a dome cannot lie flat without stretching. Here lengths change by up to 8.5 %, areas by up to 16 %: for textile or rubber, not for sheet metal or wood. A message on the component says how much.

[![Screenshot of Rhino: a dome with a grid of lines, beside it the same surface flat in one piece](img/mesh_unroll/flatten_rhino.webp)](img/mesh_unroll/flatten_rhino.webp){ target=_blank }

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Mesh** | Mesh | item | Mesh with or without ngons (faces with more than four corners), which stay whole. A face that is not flat is split into triangles. |
| **Curves** | Curve | list | Curves on the mesh that go along: openings, engravings. They part at the cuts. |
| **Shape** | Integer | item | 0 few pieces, 1 straight strips, 2 straight or curved strips, 3 blocks, 4 the best of these on the sheet, 5 even stripes, 6 one smooth piece for material that stretches. _Default: 0._ |
| **Stripe Width** | Number | item | For shape 5. 0 = a twelfth of the side of a square with the area of the mesh. _Default: 0._ |
| **Sheet** | Curve | item | Outline of the sheet: pieces are cut until they fit the rectangle round it, turned if needed. Empty = no limit. |
| **Flap Width** | Number | item | Flaps on one side of every cut, this wide. 0 = no flaps. _Default: 0._ |

## Outputs

One branch per piece, the largest first. A message on the component gives the number of pieces and how far lengths and areas are off.

| Parameter | Type | Description |
| --- | --- | --- |
| **Outlines** | Curve | Outline round the flaps, then the holes: connect it to [Geometry](geometry.md) |
| **Folds** | Curve | Lines to fold, also those of the flaps |
| **Curves** | Curve | The flat curves |
| **Labels** | Curve | A number, as lines, at every side to join: the same number twice belongs together |
| **Space** | Mesh | The same faces in space. For shape 5 this is a new mesh. |

## How it works

Everything is computed by the C++ core of OpenNest, without functions of Rhino.

**Folding.** The faces are the nodes of a graph, the edges between them its links. Kruskal's algorithm takes the links in order and folds each one that joins two pieces without an overlap. All pieces are flat all the time, so the result has no overlaps and needs no repair. A surface like a saddle, with more than 360 degrees round a point, always needs several pieces or deep cuts.

**Strips.** From every edge a strip is followed both ways, always to the side where it stays straightest. The large and straight ones are taken first, the rest is followed anew. A strip may get wider or narrower, but not bend.

**Stripes.** With Shape 5 the stripes do not follow the edges of the mesh, which often run in the wrong way: they are cut through it.

1. Every point gets a direction: along or across the curvature, or diagonal to it. It is made smooth over the mesh.
2. Borders are laid along it at even distances. Where a surface gets wider, a new stripe starts; where it gets narrower, one ends.
3. Between two borders, triangles run from one to the other. Such a strip lies flat without stretching. Between its borders it does not follow a surface that bends both ways, so narrow stripes are closer to the mesh.
4. Long stripes are cut where they would bend too much or miss the sheet. The cuts are spread, so that they do not lie side by side.

**No loose faces.** What strips and blocks leave over, one or two faces, joins the neighbour with which it needs the least sheet. A face stays alone only where it would overlap.

**Flaps.** A flap is a trapezoid beside a side. Where it would meet its own piece or another flap it is lower, or left out, and the other side of the cut gets it. Inside a slit there is no room for one.

**Best shape.** With Shape 4 and a sheet, 16 ways to cut are laid out quickly on the sheet. The best one has few sheets, well filled rectangles and not too many pieces. The message on the component lists them all. The number of sheets is an estimate; the nesting components find a tighter layout.

**One smooth piece.** [Boundary first flattening](https://doi.org/10.1145/3132705) keeps the angles and nearly the length of the border, but not the area. A dome becomes one smooth piece instead of a star.

## Elsewhere

C++ `mesh_unroll`, C# `MeshUnroll`, Python `mesh_unroll` in compas_nest, with more settings: direction of the stripes or curves that they follow, edges that are always cut, a largest fold angle, number of faces or stretch, flaps on both sides, holes for rivets in the flaps and where they will lie. Not in the Rhino command and the MCP server.

<div class="files" markdown>

<b>Example, nested</b> [Grasshopper 1](files/mesh_unroll/mesh_unroll_nest.ghx){ title="mesh_unroll_nest.ghx" } [Grasshopper 2](files/examples_gh2/mesh_unroll/mesh_unroll_nest.ghz){ title="mesh_unroll_nest.ghz" }

<b>Stripes</b> [Grasshopper 1](files/mesh_unroll/small_mesh_unroll.ghx){ title="small_mesh_unroll.ghx" } [Grasshopper 2](files/examples_gh2/mesh_unroll/small_mesh_unroll.ghz){ title="small_mesh_unroll.ghz" }

</div>
