# Credits

OpenNest by **Petras Vestartas**: the Grasshopper plug-in, the C++ engines and all additions. The engines build on published methods and ideas of others.

| Method | By |
| --- | --- |
| [SVGnest](https://github.com/Jack000/SVGnest), [Deepnest](https://github.com/Jack000/Deepnest) | Jack Qiao. No-fit polygons and a genetic algorithm, the method of `nfp_nest` |
| [DeepNestPort](https://github.com/fel88/DeepNestPort), [DeepNestSharp](https://github.com/9swampy/DeepNestSharp) | fel88 and 9swampy. Deepnest in C#, consulted for the translation to C++ |
| [jagua-rs](https://github.com/JeroenGar/jagua-rs) | Jeroen Gardeyn. Collision detection for irregular cutting and packing |
| [sparrow](https://github.com/JeroenGar/sparrow) | Jeroen Gardeyn, Greet Vanden Berghe and Tony Wauters (KU Leuven), *A fast and reliable heuristic for 2D irregular strip packing*, 2025. The method of `nest_physics` |
| [Shadoks](https://cgshop.ibr.cs.tu-bs.de/competition/cg-shop-2024/) | Solvers of the CG:SHOP 2024 competition, studied for packing strategies |
| Convolution of two outlines | Guibas, Ramshaw and Stolfi 1983; Ron Wein, *Exact and efficient construction of planar Minkowski sums using the convolution method*, 2006. The method behind the no-fit polygons |

| Library | Used for |
| --- | --- |
| [Clipper2](https://github.com/AngusJohnson/Clipper2) | Angus Johnson. Polygon clipping and offsets, version 2.0.1 with later repairs (commit 46f63917) |

License of Clipper2: [Boost Software License 1.0](https://github.com/petrasvestartas/OpenNest/blob/main/src/opennest_cpp/src/clipper2/LICENSE). If you pass OpenNest on, include it.

## What OpenNest adds { #enhancements }

- **C++:** all engines are written in C++ and build from one repository.
- **Speed:** every no-fit polygon is computed once and reused, the first ones in parallel; fast search for overlaps.
- **Quality:** up to 3600 angles, several starts with the best one kept, parts moved together at the end, exact outlines.
- **Holes:** small parts go into the holes of large ones; sheets may have holes and any outline.
- **Simplify:** fewer vertices, and the original outline always stays inside.
- **Surfaces** as parts and sheets, with their holes.
- **Grasshopper:** options on the component, a live preview, ESC keeps the best layout, Rhino stays responsive.
