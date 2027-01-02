# Credits

OpenNest's nesting engines are **C++ implementations**. The algorithms were translated to C++ from,
and build substantially on, the **published methods and ideas** of the projects below — with many additions
of our own (see the **Enhancements** section of the
[online docs](https://petrasvestartas.github.io/OpenNest/references/#enhancements)). We gratefully credit the
original authors for the underlying techniques.

## Nesting algorithms (methods translated & extended)

- **SVGnest** — Jack Qiao. No‑fit‑polygon + genetic‑algorithm method behind the NFP engine; our `nfp_nest`
  is a C++ re‑implementation. <https://github.com/Jack000/SVGnest>
- **Deepnest** — Jack Qiao. Desktop evolution of SVGnest. <https://github.com/Jack000/Deepnest>
- **DeepNestPort** (fel88) and **DeepNestSharp** (9swampy, based on DeepNestPort) — Deepnest in C#, consulted for the
  translation. <https://github.com/fel88/DeepNestPort> · <https://github.com/9swampy/DeepNestSharp>

## Physics / strip‑packing (method behind `nest_physics`)

OpenNestCollision is a C++ port of these two projects, with our own additions.

- **jagua‑rs** — Jeroen Gardeyn. Collision‑detection engine for 2D irregular cutting & packing.
  <https://github.com/JeroenGar/jagua-rs>
- **sparrow** — *"A fast and reliable heuristic for 2D irregular strip packing"*, Jeroen Gardeyn,
  Greet Vanden Berghe & Tony Wauters (KU Leuven), 2025. <https://github.com/JeroenGar/sparrow>

## Packing research studied

- **Shadoks** — the team's CG:SHOP 2024 *maximum polygon packing* solvers; studied for packing strategy.
  <https://cgshop.ibr.cs.tu-bs.de/competition/cg-shop-2024/>
- …and **many other references** on irregular nesting and restart/diversification strategies.

## Test models

- **BoomBox** (Microsoft), **Lantern** (Microsoft, Frank Galligan), **Corset** (Microsoft, UX3D) and **SciFiHelmet**
  (Michael Pavlovic, Norbert Nopper) — from the glTF Sample Assets of the Khronos Group, CC0.
  <https://github.com/KhronosGroup/glTF-Sample-Assets>
- **xatlas** — Jonathan Young, MIT. Only downloaded for a comparison, not part of OpenNest. <https://github.com/jpcy/xatlas>

## 3D packing (method behind `nest_spectral`)

- **Spectral packing** — *"Dense, Interlocking‑Free and Scalable Spectral Packing of Generic 3D Objects"*, Qiaodong Cui,
  Victor Rong, Desai Chen & Wojciech Matusik (MIT, Inkbit), SIGGRAPH 2023.
- **psacking** — Vrroom (MIT). OpenNest3D is a CPU port of it. <https://github.com/Vrroom/psacking>

## Geometry methods

- **Convolution of two outlines** — Leonidas Guibas, Lyle Ramshaw & Jorge Stolfi, *"A kinetic framework for computational geometry"*, FOCS 1983;
  Ron Wein, *"Exact and efficient construction of planar Minkowski sums using the convolution method"*, ESA 2006. The no-fit polygons
  are built this way, in our own code.

- **Boundary first flattening** — Rohan Sawhney & Keenan Crane, *"Boundary First Flattening"*, ACM Transactions on Graphics 37 (1), 2017,
  <https://arxiv.org/abs/1704.06873>. `mesh_unroll/flatten.h` follows the paper, in our own code.
- **Unfolding a mesh through a spanning tree of its faces** — Joseph Kruskal, *"On the shortest spanning subtree of a graph"*, 1956, for the order;
  Rainer Straub & Hartmut Prautzsch, *"Creating optimized cut-out sheets for paper models from meshes"*, 2011, for long edges that stay
  together. In practice known from NGon (Petras Vestartas), Ivy (Andrei Nejur) and the work of Marc Fornes / THEVERYMANY. Our own code.
  Large faces first, which opens a torus as one comb, is shown in a video of Ivy ("unroll optimization").
- **Stripes through a mesh** — Felix Knöppel, Keenan Crane, Ulrich Pinkall & Peter Schröder, *"Stripe Patterns on Surfaces"*, ACM Transactions on
  Graphics 34 (4), 2015. `mesh_unroll/stripe_pattern.h` follows the paper, in our own code. Stripes along a field of directions, cut to length
  by how far they bend, are known from the built work of Marc Fornes / THEVERYMANY.

## Geometry libraries (used directly)

- **Clipper2** — Angus Johnson. Polygon clipping & offsetting. Vendored unchanged in `src/cpp/third_party/clipper2`: version 2.0.1 with the
  repairs after it, commit `46f63917` of 4 March 2026 (without the triangulation source, which is not used). <https://github.com/AngusJohnson/Clipper2>

- **pocketfft** — Martin Reinecke (BSD‑3). Fourier transforms, unchanged in `src/cpp/third_party/pocketfft`.
  <https://github.com/mreineck/pocketfft>

## OpenNest

Original **OpenNest** Grasshopper plugin, the C++ translation, and all enhancements by **Petras Vestartas**.
<https://github.com/petrasvestartas/OpenNest>

---

Clipper2 is under the Boost Software License 1.0, full text in [src/cpp/third_party/clipper2/LICENSE](src/cpp/third_party/clipper2/LICENSE).
Each project above keeps its own license. If you redistribute OpenNest, include the upstream licenses for the components you bundle (Clipper2).
