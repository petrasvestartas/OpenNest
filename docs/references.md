# Credits

OpenNest by **Petras Vestartas**: the Grasshopper plug-in, the C++ engines and all additions. The engines build on published methods and ideas of others.

| Method | By |
| --- | --- |
| [SVGnest](https://github.com/Jack000/SVGnest), [Deepnest](https://github.com/Jack000/Deepnest) | Jack Qiao. No-fit polygons and a genetic algorithm, the method of `nfp_nest` |
| [DeepNestPort](https://github.com/Dragnalith/DeepnestPort), [DeepNestSharp](https://github.com/Wedg/DeepNestSharp) | C# versions that helped with the translation |
| [jagua-rs](https://github.com/JeroenGar/jagua-rs) | Jeroen Gardeyn. Collision detection for irregular cutting and packing |
| [sparrow](https://github.com/JeroenGar/sparrow) | Jeroen Gardeyn, Greet Vanden Berghe and Tony Wauters (KU Leuven), *A fast and reliable heuristic for 2D irregular strip packing*, 2025. The method of `nest_physics` |
| [Shadoks](https://cgshop.ibr.cs.tu-bs.de/competition/cg-shop-2024/) | Solvers of the CG:SHOP 2024 competition, studied for packing strategies |

| Library | Used for |
| --- | --- |
| [Clipper2](https://github.com/AngusJohnson/Clipper2) | Angus Johnson. Polygon clipping and offsets |
| [Boost.Polygon](https://www.boost.org/) | No-fit polygons in `nfp_nest` |

Each library keeps its own licence. If you pass OpenNest on, include the licences of the libraries you bundle.

## What OpenNest adds { #enhancements .fold }

- **C++:** all engines are written in C++ and build from one repository.
- **Speed:** every no-fit polygon is computed once and reused, the first ones in parallel; fast search for overlaps.
- **Quality:** up to 3600 angles, several starts with the best one kept, parts moved together at the end, exact outlines.
- **Holes:** small parts go into the holes of large ones; sheets may have holes and any outline.
- **Simplify:** fewer vertices, and the original outline always stays inside.
- **Surfaces** as parts and sheets, with their holes.
- **Grasshopper:** options on the component, a live preview, ESC keeps the best layout, Rhino stays responsive.
