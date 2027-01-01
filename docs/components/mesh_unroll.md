# Unroll Mesh

Lays a mesh flat in pieces without overlaps. Most edges fold, the others are cut. Faces with more than four corners (ngons) stay whole.

[![Flat pieces of a dodecahedron, a torus, a saddle, a sphere and a dome](img/mesh_unroll/flat_pieces.webp)](img/mesh_unroll/flat_pieces.webp){ target=_blank }

Mountain folds are red and valley folds blue in this picture. For surfaces that bend in one direction only, [Unroll](unroll.md) is more exact: it works on the surface itself.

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
| **Shape** (Sh) | Integer | item | 0 free, 1 straight strips, 2 straight or curved strips, 3 blocks that fill a rectangle. 4 = all are tried on the sheet and the best one is taken. _Default: 0._ |
| **Regular** (Re) | Number | item | For shapes 1 to 3: how regular the pieces are, 0.95 nearly perfect, 0.6 loose. 0 = 0.9. _Default: 0._ |
| **Straightness** (S) | Number | item | For shape 4: 0 = few sheets, 1 = pieces that fill their rectangles, or between. _Default: 0._ |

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

## How it works

**Folding.** The faces are the nodes of a graph, the edges between them its links. Kruskal's algorithm takes the links in order and folds each one that joins two pieces without an overlap. All pieces are flat all the time, so the result has no overlaps and needs no repair. A surface like a saddle, with more than 360 degrees round a point, always needs several pieces or deep cuts.

**Strips.** From every edge a strip is followed both ways, always to the side where it stays straightest. The large and straight ones are taken first, the rest is followed anew. A strip may get wider or narrower, but not bend.

[![A torus and a saddle, free and in straight strips](img/mesh_unroll/strips.webp)](img/mesh_unroll/strips.webp){ target=_blank }

**Best shape.** With Shape 4 and a sheet, 16 ways to cut are laid out quickly on the sheet. The best one has few sheets, well filled rectangles (**Straightness** says which counts more) and not too many pieces. The report lists them all. The number of sheets is an estimate; the nesting components find a tighter layout.

**Flatten.** Boundary first flattening keeps the angles and nearly the length of the border, but not the area. A dome becomes one smooth piece instead of a star, for material that stretches. Give a **Max Stretch** for material that stretches little.

Not there yet: flaps for glue.
