# Unroll Mesh

Lays a mesh flat in pieces without overlaps. Most edges fold, the others are cut. Faces with more than four corners (ngons) stay whole.

[![A dodecahedron, a saddle and a dome, below them their flat pieces on sheets](img/mesh_unroll/flat_pieces.webp)](img/mesh_unroll/flat_pieces.webp){ target=_blank }

For surfaces that bend in one direction only, [Unroll](unroll.md) is more exact: it works on the surface itself.

=== "Grasshopper 1"

    [![Screenshot of Grasshopper 1: a mesh and four sliders go into Unroll Mesh, a panel shows the report](img/mesh_unroll/gh1_canvas.webp)](img/mesh_unroll/gh1_canvas.webp){ target=_blank }

=== "Grasshopper 2"

    [![Screenshot of Grasshopper 2: a mesh and four sliders go into Unroll Mesh, a panel shows the report](img/mesh_unroll/gh2_canvas.webp)](img/mesh_unroll/gh2_canvas.webp){ target=_blank }

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Mesh** (M) | Mesh | item | Mesh with or without ngons. A face that is not flat is split into triangles. |
| **Cuts** (C) | Curve | list | Curves along edges that are always cut |
| **Flatten** (F) | Boolean | item | False: every face keeps its shape and the edges fold. True: smooth pieces are stretched flat as a whole. _Default: False._ |
| **Order** (O) | Integer | item | What stays together first: 1 long edges, 2 flat edges, 3 both alike, 4 from the middle outwards, 5 large faces. 0 = all are tried, and the result with the fewest pieces is taken. _Default: 0._ |
| **Max Faces** (MF) | Integer | item | Most faces in a piece. 0 = no limit. _Default: 0._ |
| **Max Angle** (MA) | Number | item | An edge that folds more than this angle in degrees is cut. 0 = no limit. _Default: 0._ |
| **Max Stretch** (MS) | Number | item | For Flatten: no side of a face changes its length by more percent than this. Pieces are cut in two until it holds. 0 = no limit. _Default: 0._ |
| **Sheet Width** (W) | Number | item | Every piece fits a sheet of this size, turned if needed. 0 = no limit. _Default: 0._ |
| **Sheet Height** (H) | Number | item | Height of the sheet. _Default: 0._ |
| **Curves** (Cu) | Curve | list | Curves on the mesh that go along: openings, engravings. They part at the cuts. A curve beside the mesh is laid where the mesh is nearest. |
| **Points** (P) | Point | list | Points on the mesh that go along |
| **Shape** (Sh) | Integer | item | 0 free, 1 straight strips, 2 straight or curved strips, 3 blocks that fill a rectangle. 4 = all these are tried on the sheet and the best one is taken. 5 = even stripes cut through the mesh. _Default: 0._ |
| **Regular** (Re) | Number | item | For shapes 1 to 3: how regular the pieces are, 0.95 nearly perfect, 0.6 loose. 0 = 0.9. For stripes: how straight, 0 = 0.5, which lets them bend by their width. _Default: 0._ |
| **Straightness** (S) | Number | item | For shape 4: 0 = few sheets, 1 = pieces that fill their rectangles, or between. _Default: 0._ |
| **Direction** (D) | Integer | item | For stripes: 1 along tubes, 2 round them, 3 diagonal. 0 = the one with the fewest and straightest pieces. _Default: 0._ |
| **Stripe Width** (SW) | Number | item | For stripes. 0 = a twelfth of the side of a square with the area of the mesh. _Default: 0._ |
| **Stripe Length** (SL) | Number | item | For stripes: the longest piece. 0 = the sheet, or 15 widths without one. _Default: 0._ |
| **Guides** (G) | Curve | list | For stripes: curves on the mesh that they follow, in place of **Direction** |
| **Flaps** (Fl) | Integer | item | 0 none, 1 on one side of every cut, 2 on both sides, 3 also on the border of the mesh. _Default: 0._ |
| **Flap Width** (FW) | Number | item | 0 = a quarter of the stripe, or of a usual edge. _Default: 0._ |
| **Rivet Size** (RS) | Number | item | Diameter of holes for rivets, in the flaps and in the pieces they lie on. 0 = none. _Default: 0._ |
| **Rivet Spacing** (RD) | Number | item | About the distance from hole to hole on a flap. 0 = 10 diameters. _Default: 0._ |

## Outputs

One branch per piece, the largest first.

| Parameter | Type | Description |
| --- | --- | --- |
| **Mesh** (M) | Mesh | The flat piece |
| **Outlines** (O) | Curve | Its outline, then its holes: connect it to a nesting component |
| **Mountains** (Mo) | Curve | Edges that fold away from the viewer |
| **Valleys** (V) | Curve | Edges that fold towards the viewer |
| **Label Points** (LP) | Point | Middle of every side to join |
| **Labels** (L) | Text | Number of every side to join: the same number twice belongs together |
| **Curves** (Cu) | Curve | The flat curves |
| **Points** (P) | Point | The flat points |
| **Report** (Rep) | Text | Number of pieces, and how far lengths and areas are off |
| **Flap Folds** (FF) | Curve | Where the flaps bend. The outlines go round the flaps. |
| **Space** (Sp) | Mesh | The same faces in space. For stripes this is a new mesh. |
| **Rivets** (Ri) | Curve | The holes for rivets, as circles |

## How it works

**Folding.** The faces are the nodes of a graph, the edges between them its links. Kruskal's algorithm takes the links in order and folds each one that joins two pieces without an overlap. All pieces are flat all the time, so the result has no overlaps and needs no repair. A surface like a saddle, with more than 360 degrees round a point, always needs several pieces or deep cuts.

**Strips.** From every edge a strip is followed both ways, always to the side where it stays straightest. The large and straight ones are taken first, the rest is followed anew. A strip may get wider or narrower, but not bend.

[![A torus in one piece and in 28 straight strips](img/mesh_unroll/strips.webp)](img/mesh_unroll/strips.webp){ target=_blank }

**Stripes.** With Shape 5 the stripes do not follow the edges of the mesh, which often run in the wrong way: they are cut through it.

[![Stripes along, round and diagonally over a branching tube, and their flat pieces on sheets](img/mesh_unroll/stripes.webp)](img/mesh_unroll/stripes.webp){ target=_blank }

1. Every point gets a direction: along or across the curvature, diagonal to it, or that of the **Guides**. It is made smooth over the mesh.
2. Borders are laid along it at even distances. Where a surface gets wider, a new stripe starts; where it gets narrower, one ends.
3. Between two borders, triangles run from one to the other. Such a strip lies flat without stretching. Between its borders it does not follow a surface that bends both ways, so narrow stripes are closer to the mesh.
4. Long stripes are cut where they would bend too much or miss the sheet. The cuts are spread, so that they do not lie side by side.

**No loose faces.** What strips and blocks leave over, one or two faces, joins the neighbour with which it needs the least sheet. A face stays alone only where it would overlap.

**Flaps.** A flap is a trapezoid beside a side. Where it would meet its own piece or another flap it is lower, or left out, and the other side of the cut gets it. Inside a slit there is no room for one.

**Rivets.** A flap lies on the piece beyond its cut. Every rivet has a hole in the flap and one in that piece, which meet when the flap is folded. A hole is left out where less than 1.5 diameters from its middle to an edge or a fold are free, where it would be nearer than 3 diameters to another one, and where a second flap lies between. So a flap needs a width of at least 3 diameters; without **Flap Width** it gets 4 or more.

[![Stripes with flaps and rivet holes](img/mesh_unroll/rivets.webp)](img/mesh_unroll/rivets.webp){ target=_blank }

**Best shape.** With Shape 4 and a sheet, 16 ways to cut are laid out quickly on the sheet. The best one has few sheets, well filled rectangles (**Straightness** says which counts more) and not too many pieces. The report lists them all. The number of sheets is an estimate; the nesting components find a tighter layout.

**Flatten.** Boundary first flattening keeps the angles and nearly the length of the border, but not the area. A dome becomes one smooth piece instead of a star, for material that stretches. Give a **Max Stretch** for material that stretches little.

<div class="files" markdown>

<b>Example</b> [Grasshopper 1](files/mesh_unroll/small_mesh_unroll.ghx){ title="small_mesh_unroll.ghx" } [Grasshopper 2](files/examples_gh2/mesh_unroll/small_mesh_unroll.ghz){ title="small_mesh_unroll.ghz" }

</div>
