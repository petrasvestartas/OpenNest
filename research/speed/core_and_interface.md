# From Grasshopper to the solver and back

The C++ part is measured with `src/opennest_core/tests/core_bench.cpp` (median of five, one core). It prints a checksum
of every result, so two builds can be compared. The C# part needs Rhino: **everything about C# below is read from the
code, not measured.**

## C++ core

| Function | Small | Typical | Large | Grows with | Verdict |
| --- | ---: | ---: | ---: | --- | --- |
| escape of a curve past its outline, 32 / 256 / 2048 points | 0.17 ms | 8.4 ms | 335 ms | points squared | replaced |
| the same now | 0.09 ms | 1.1 ms | 14 ms | about points x root of points | fine |
| simplify outline | 0.03 ms | 0.46 ms | 2.7 ms | points; worst case squared | fine |
| offset with round corners | 0.03 ms | 0.29 ms | 1.7 ms | points | fine |
| keep-outs of a curved sheet | 0.03 ms | 0.47 ms | 16 ms | points squared, once per sheet | fine |
| inscribed circle | 0.02 ms | 0.11 ms | 0.9 ms | points | fine |
| convex hull, 100 / 1000 / 10,000 points | 0.003 ms | 0.07 ms | 1.1 ms | n log n | fine |
| oriented box, 100 / 1000 hull points | 1.5 ms | | 165 ms | faces x hull points | improve one day |
| whole job, 100 / 1000 / 10,000 parts in one batch | 0.27 ms | 2.2 ms | 30 ms | parts | fine |
| whole job, 10,000 parts in 1000 batches | | | 87 ms | batches x parts | fine |

"Whole job" is adding, flattening, reading back and assembling: 3 microseconds per part. Copying through the C interface
does not matter.

The escape is measured for every curved outline, at least twice. 500 different parts with 256 points took about 8 s
before the solver started, now 1 s, plus the time Rhino needs to evaluate the curve about 8 times per outline point.

## C#

| What | Cost | State |
| --- | --- | --- |
| Live preview | every 120 ms the outlines of all copies were rebuilt and the viewport redrawn, also without a new layout | done: only for a new layout (Grasshopper 1) |
| Rhino Objects | every object measured against every outline | done: bounding boxes first |
| Sorting curves of a part | nearest neighbour, squared; **stopped after 1001 curves and lost the rest** | loss fixed; squared is acceptable up to some 10,000 curves |
| Change detection in OpenNest1 (`ComputeSig`) | evaluates 9 points by arc length on every curve at every recompute | proposal: hash of the control points |
| `nest_geo.identify_groups` | search tree, but a NURBS curve for each outline even without neighbours | proposal: create it when first needed |
| Rhino Objects in Grasshopper 2 | same loop as above | proposal: `brep_lookup`, five lines; the file has just been rewritten by its owner |
| Grasshopper 2 preview | redraws at every report because the text is drawn in the viewport | fine |

Sorting also has a small mistake that is left alone because repairing it changes the output: the last curve of a chain
is never flipped (`for (int j = 2; j < n; j++)` should include `n`).

## Outline with an offset (2026-12-23)

`on_clearance_ring` replaces `on_offset_ring` for parts. Five jobs (rectangles, mixed, curved, holes, a real shop file), offsets 1, 2, 5, 10,
rotations 4 and free, seeds 1 to 4: 160 pairs per solver. NFP 10 generations, the others the same budget. Gap = smallest gap / wanted gap.

| solver | points | CPU | sheets | length | smallest gap | more / fewer sheets |
|---|---|---|---|---|---|---|
| NFP | 1784 to 718 | 0.35 | 2.29 to 2.21 | 1975 to 1951 | 0.9938 to 1.0000 | 0 / 13 |
| collision | same | 0.64 | 2.55 to 2.54 | 2176 to 2183 | 0.9986 to 1.0000 | 1 / 2 |
| constructive (time limit 2 s) | same | 1 | 2.31 to 2.35 | 2016 to 1990 | 0.9966 to 1.0000 | 15 / 8 |

The constructive row is misleading: seeds hardly change its layouts, so four seeds count one job four times. With 320 different jobs instead
(five parts lists, 32 offsets from 1 to 11.5, rotations 4 and free, one seed each, 2 s):

| outline | sheets | against the old one: fewer / more | layouts with a gap more than 0.01 % too small |
|---|---|---|---|
| old | 2.366 | | 103 |
| old, moved out until the gap holds | 2.400 | 5 / 16 | 0 |
| new | 2.359 | 11 / 9 | 0 |

Single jobs go either way. Shop file, offset 10: the old layouts with 2 sheets had gaps 0.15 % too small at 4 rotations; with free rotation some
were valid and the search does not find them now. Tried without gain: a finer internal outline (`NC_PROXY_TOL`), 7 fewer and 4 more, not repeated on
new jobs. More candidate points cannot help: the search takes the first free position in its direction, always a corner of the free region.
