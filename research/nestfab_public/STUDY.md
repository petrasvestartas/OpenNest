# How NestFab nests: the public record, and what it means for the constructive solver

Status: study and diagnosis written 2026-12-22; results of the experiments are in
section 8.

## 1. Scope and rules of evidence

The statements below about NestFab come from public sources: the vendor's web sites and support pages, the
published papers and PhD theses of the people who founded the vendor, the UK company register and a few
trade pages.

Every statement below carries one of three marks:

- **stated**: the cited page or paper says it. "stated (excerpt)" means only a search-result excerpt was
  readable (the page itself refused automated reading), which is weaker.
- **inferred**: my reading; the sources do not say it in so many words.
- **unknown**: looked for and not found.

Two limits of the reading itself. Web pages and PDFs were read through a fetch tool that answers
questions about a page with a small language model, so quotes are as that tool returned them; the Hellier
thesis is a scanned document. The load-bearing passages (Hellier chapters 7, 8 and 10, the 2006 and 2007
papers, the company register) were read twice, by two independent queries, and agreed. The Whitwell thesis
was read once.

Source keys used below:

| key | source |
|---|---|
| NF-home | https://www.nestfab.com/ |
| NF-feat | https://www.nestfab.com/features |
| NF-faq | https://www.nestfab.com/faqs |
| NF-v3 | https://www.nestfab.com/v3 and https://support.nestfab.com/support/solutions/articles/8000048548 |
| NF-ultra | https://support.nestfab.com/support/solutions/articles/8000076396-standard-vs-ultra |
| NF-price | https://www.nestfab.com/pricing |
| NF-remn | https://support.nestfab.com/support/solutions/articles/8000081860-sheet-remnants |
| NF-hw | https://support.nestfab.com/support/solutions/articles/8000124679-nestfab-hardware-requirements |
| NF-cnc | https://support.nestfab.com/support/solutions/articles/8000124677-cnc-or-nc-support-in-nestfab- |
| ES-about | https://www.efficientsoftware.co.uk/about-us/ |
| ES-home | https://www.efficientsoftware.co.uk/ |
| MN | https://www.mynesting.com/ and http://www.mynesting.com/release-notes/ |
| CF | http://www.cutfab.com |
| CH | UK Companies House: https://find-and-update.company-information.service.gov.uk/company/05175065 and https://find-and-update.company-information.service.gov.uk/company/08918202 |
| H13 | R. Hellier, "The industrial application of new irregular cutting and packing algorithms", PhD thesis, University of Nottingham, 2013: https://repository.nottingham.ac.uk/handle/123456789/34965 |
| W04 | G. Whitwell, "Novel heuristic and metaheuristic approaches to cutting and packing", PhD thesis, University of Nottingham, 2004: https://www.graham-kendall.com/papers/w2005.pdf |
| OR06 | Burke, Hellier, Kendall, Whitwell, "A new bottom-left-fill heuristic algorithm for the two-dimensional irregular packing problem", Operations Research 54 (2006): https://www.graham-kendall.com/papers/bhkw2006.pdf |
| EJOR07 | Burke, Hellier, Kendall, Whitwell, "Complete and robust no-fit polygon generation for the irregular stock cutting problem", EJOR 179 (2007): https://www.graham-kendall.com/papers/bhkw2007.pdf |
| OR10 | Burke, Hellier, Kendall, Whitwell, "Irregular packing using the line and arc no-fit polygon", Operations Research 58 (2010), abstract only: https://www.stir.ac.uk/research/hub/publication/694323 |
| IJOC09 | Burke, Kendall, Whitwell, "A simulated annealing enhancement of the best-fit heuristic for the orthogonal stock-cutting problem", INFORMS J. Computing 21 (2009): https://www.graham-kendall.com/papers/bkw2009.pdf |
| REF14 | University of Nottingham, REF 2014 impact template (computer science): https://results.ref.ac.uk/ (document "ImpactTemplate", submission 1556) |
| ZUND | https://www.largeformatreview.com/print-software/workflow/zund-launch-autonest-software/ |
| CARL | https://carlsondesign.com/products/nestfab-and-nestfab-ultra-performance/ |
| PES | https://www.pesmedia.com/investing-in-nesting (refused automated reading; search excerpt only) |

## 2. Who makes it and where the technology comes from

| statement | mark | source |
|---|---|---|
| NestFab is made by Efficient Software Ltd, Nottingham, UK. Its founders are Glenn Whitwell and Robert Hellier, both with a PhD in nesting from the University of Nottingham. | stated | ES-about, NF-home, CH |
| Efficient Software Ltd was incorporated on 3 March 2014 with Whitwell and Hellier as directors. | stated | CH |
| The predecessor was Aptia Solutions Ltd (incorporated 9 July 2004, dissolved 6 October 2015, same registered address), "a University of Nottingham spin-out company specifically set up to exploit the intellectual property outlined in this thesis". | stated | CH, H13 ch. 1 |
| The research began in 2000 with an industrial partner, Esprit Automation Ltd (plasma cutting machines, CAD/CAM product Procut), whose old nesting was bitmap based and single pass. | stated | H13 ch. 1, W04 ch. 1 |
| In 2013 Aptia's products used three elements of the thesis research: "Heuristic Search Techniques - used in chapters 4 and 6", "Line Arc no-fit polygon - used in chapter 6", "Non-greedy placements - used in chapter 7". | stated | H13 section 8.2 |
| "The entire range of Aptia nesting products use the same highly optimised automatic nesting library, including the above techniques and further commercially sensitive developments." | stated | H13 section 8.2 |
| NestFab is listed in 2013 as an Aptia product: "a simple to use and inexpensive DXF in DXF out buy once application that performs similar functionality to the successful MyNesting product". | stated | H13 section 8.3.5 |
| NestFab was launched in 2010 with the "Standard" engine; the "Ultra Performance" engine came in 2015 as a paid add-on. | stated | NF-ultra |
| The Standard engine is the library described in the 2013 thesis (bottom-left-fill, line and arc no-fit polygon, search over the part order, non-greedy placement). | inferred | dates in NF-ultra and H13 fit; no source says it |
| How the Ultra engine works. The latest academic text is from 2013, two years before Ultra. | unknown | - |
| Ultra "uses smart tiling technology to find the most efficient arrangement of repeating patterns". | stated (excerpt) | PES |
| Patents by the founders or their companies on nesting: none found in a patent search by inventor and assignee (not exhaustive). | inferred | search only |

## 3. Topic by topic

### 3.1 Geometry: exact arcs or polygons, tolerance

| statement | mark | source |
|---|---|---|
| Shapes are loops of lines and true circular arcs. A line is "represented by its start and end points"; an arc by "a centre point, radius, start angle, and offset angle"; a shape is one outer loop and any number of inner loops (holes); self-crossing outlines are not allowed. | stated | OR06 section 3.1, H13 ch. 4 |
| The authors reject polygonal approximation of arcs for the final geometry: "there will always be inaccuracy when modelling arcs as a series of lines"; fewer lines lose accuracy, more lines slow every operation. | stated | OR06 section 2.1, H13 ch. 4 |
| Measured cost of approximated arcs in their own no-fit polygon code: about 1000 no-fit polygons per second on line-only data, but 66 per second on Swim and 92 per second on Profiles9, whose pieces have up to 67 segments "due to approximation of arcs". | stated | EJOR07 section 5 |
| Arcs cannot be avoided in practice because spacing and kerf are handled by growing the shapes, which rounds every convex corner. | stated | W04 section 2.7, H13 ch. 6 |
| Geometry is floating point with a tolerance; every line, arc or point is "regarded as a region of space of some acceptable error tolerance". Exact arithmetic was rejected for speed. Intersections are computed "to an accuracy of 10^-9 metres". | stated | H13 section 3.1, OR06 section 2.1 |
| Approximations "come at the cost of accuracy of representation which can often lead to wasted space". | stated | H13 ch. 2 |
| The published methods do not simplify outlines for the search; the answer to slow geometry was a faster exact primitive (the no-fit polygon), not a coarser shape. | inferred | whole of H13, OR06 |
| The NestFab importer reads DXF and DWG, removes duplicate lines and arcs and has "adjusted tolerances". | stated | NF-v3 |
| The numeric tolerances of the product, and whether the Ultra engine keeps true arcs. | unknown | - |

### 3.2 No-fit polygon (NFP)

| statement | mark | source |
|---|---|---|
| The NFP is built by "orbital sliding": one shape slides around the other while touching it. Two stages: the sliding loop gives the outer path; a search for further "start points" on edges not yet visited gives the inner loops (places where the moving shape fits into a concavity or hole of the other). | stated | EJOR07 section 3 |
| It handles the cases where earlier methods failed: interlocking concavities, sliding through an exact-width passage, jigsaw pieces that fit with no play (a single feasible point), and holes. | stated | EJOR07 section 4 |
| Generation times on a 2 GHz Pentium 4: Jakobs1 10,000 NFPs in 5.57 s; Swim 400 in 6.08 s; Profiles9 4,096 in 44.3 s; Poly5b 90,000 in 141.9 s. | stated | EJOR07 table 2 |
| The number of NFPs is (shapes x rotations) squared. It is reduced by reuse: when the relative orientation of two shapes is unchanged the NFP "can simply be copied and rotated by the difference", and NFP(A,B) also serves (B,A). Example: 4096 to 408. | stated | W04 ch. 9, 10 |
| A later version handles arcs directly ("the first to handle arcs robustly without decomposing to their line approximations"); the sliding vectors become arcs. | stated | OR10 abstract, H13 ch. 6 |
| The same line and arc NFP "is also used for robust spacing and cut offsetting calculations": the spacing outline is the NFP of the shape with a circle. | stated | H13 section 8.2 and ch. 10 |
| Whether the start-point search (holes, interlocking) works with arcs in the product. | unknown | - |

### 3.3 Candidate positions and the placement rule

| statement | mark | source |
|---|---|---|
| First published method (2006): bottom-left-fill without NFP. Each shape starts at the lower left of the sheet; while it overlaps a placed shape, the overlap of the two intersecting primitives is resolved exactly by moving the shape up; past the top edge it returns to the bottom and moves right "by a certain value (known as the resolution)". So y is exact and x is a grid. | stated | OR06 sections 3.2-3.4 |
| The numeric x resolution. | unknown | not given in OR06, H13 or W04 |
| A further copy of the same shape "starts from where the previous copy of the shape was placed" (a part that failed left of that point cannot fit there later). | stated | OR06 section 3.4 |
| Second method (2010): the same bottom-left-fill with the NFP as the overlap test; the vertical move out of an overlap is one step, to the nearest NFP crossing above. Layouts are generated about 10 times faster on Swim and 22 times faster on Profiles9. | stated | H13 ch. 6 |
| Known weakness, named by the author: "whilst entirely accurate in the y axis, required a discrete x value", so "more efficient placement positions could have been overlooked". | stated | H13 section 7.1 |
| Third method (thesis ch. 7): candidate positions are "the intersection points between the in position no-fit polygons and some of the free vertices of the no-fit polygons"; a candidate is dropped if it lies inside any NFP or outside the sheet's inner-fit polygon; the default choice is "the left most lowest of the feasible points". The placed shapes are not merged into one outline. | stated | H13 section 7.3 |
| Non-greedy placement: because "excessively greedy placement was one cause of user dissatisfaction", a part may take a position that is not the leftmost. "Shape Ratio": a candidate is admissible when (its right bound minus the best right bound) / (difference of top bounds) is at most a limit between 0 and 1; among admissible points the one farthest in y from the leftmost point is taken. "Sequence Factor": the allowance shrinks along the sequence, so the last parts are placed greedily. | stated | H13 sections 7.2-7.6 |
| Effect reported by the author: Profiles7 solved to optimality, not possible with greedy placement; non-greedy averages beat greedy averages in 61 % of problems; no new best results on the literature benchmarks, "reasonably competitive". | stated | H13 sections 7.7-7.8 |
| Which of the three placement methods the shipped engines use, and whether Ultra still places parts one at a time. | unknown | - |

### 3.4 Part order and search

| statement | mark | source |
|---|---|---|
| A layout is decoded from a sequence: "Shapes are always packed in the order they appear in the input sequence." | stated | OR06 section 3.4 |
| Start orders: decreasing area and decreasing length; neither dominates. | stated | OR06 section 3.5, H13 ch. 6 |
| The search changes the sequence and decodes again: hill climbing and tabu search, with packing length as the objective; "neighbourhood size of five solutions and a tabu list length of 200 solutions". | stated | OR06 section 3.5 |
| Moves: "1 Opt removes a randomly chosen shape and inserts it at a random location in the sequence"; 2, 3 and 4 Opt swap that many shapes; N Opt swaps a random number. The thesis gives the mix: 1 Opt 40 %, 2 Opt 30 %, 3 Opt 15 %, 4 Opt 10 %, N Opt 5 %. | stated | OR06 section 3.5, H13 section 4.7 |
| Budgets in the papers: 100 iterations x 10 runs; later 10 runs of 5 minutes; "the majority of problems being solved within five minutes". | stated | OR06 abstract and section 5, H13 ch. 6 |
| Genetic algorithms were tried early and dropped for memory and speed. | stated | H13 section 3.5 |
| This sequence search is what the products sell as continuous improvement: the techniques allow "Aptia's products to offer the on-going search mechanism, which is a unique selling point"; AptiaNest lets customers "leave the system finding improved layouts until required for cutting". | stated | H13 sections 8.2, 8.3.1 |
| Both NestFab engines use "continual optimization" until stopped, with a first result within seconds. | stated | NF-ultra |
| For rectangles the same group places most parts with a best-fit rule and reorders only the last 30 with simulated annealing in 60 s. | stated | IJOC09 |
| The search used inside today's engines (moves, acceptance rule, restarts). | unknown | - |

### 3.5 Rotations

| statement | mark | source |
|---|---|---|
| In the papers each instance has a fixed set of angles (0; 0/180; 90 degree steps; 45; 15). At each placement every allowed angle is tried and the "least costly" is kept; the first shape goes in "the orientation that yields the smallest bounding rectangle width". The cost is not defined further. | stated | OR06 section 3.4, W04 ch. 7 |
| The product rotates parts in single-degree steps with an allowance per part; Ultra adds "Any" angle and "Tilt" (a small extra turn around the allowed angles, example 180 +/- 3 degrees, for grained material). | stated | NF-ultra, NF-price |
| How free rotation is searched in Ultra. The published work of the group has no method for continuous rotation. | unknown | - |
| With one-degree steps the NFP count explodes (360 angles squared), so an engine that offers them cannot precompute all NFPs; it must generate them on demand or choose angles first. | inferred | arithmetic from W04 ch. 9 |

### 3.6 Hole filling and part-in-part

| statement | mark | source |
|---|---|---|
| "hole filling, shapes with concavities, and jigsaw-type shapes" are named requirements of the 2006 method. | stated | OR06 section 2.1 |
| With the NFP, holes of a placed shape are inner loops of the NFP, and candidates include "all points of any inner loop of an in place no-fit polygon". | stated | H13 section 7.3, EJOR07 section 4.4 |
| Filling of gaps left by earlier parts follows from the rule itself: every shape starts again at the lower left and takes the first free position, so later (smaller) parts enter gaps and holes without a special step. | inferred | OR06 sections 3.3-3.4 |

### 3.7 Clusters, pairs, repeated nests, tiling

| statement | mark | source |
|---|---|---|
| No published algorithm of the group pairs, clusters or tiles parts. | inferred | OR06, EJOR07, OR10, H13, W04 as read |
| As future work Whitwell proposes NFP analysis "for the pre-clustering of shapes" ("A nesting algorithm would then treat these clusters as a single shape") and freezing dense regions of a layout; Hellier proposes parallel searches that share the "best result and good shape clusters". | stated | W04 ch. 10, H13 section 10.2 |
| The product can favour repeated layouts: "Favouring repeated nests where possible can dramatically reduce programming time"; Ultra has three settings, Best Efficiency / Balanced Repeats / Prefer Repeats. | stated | NF-feat, NF-ultra |
| Ultra "uses smart tiling technology to find the most efficient arrangement of repeating patterns". | stated (excerpt) | PES |
| A sister product states "combining kits in pairs alone can contribute towards 5-10% of material savings". | stated | CF |
| How repeats and tiling are computed. | unknown | - |

### 3.8 Multi-sheet and stock choice

| statement | mark | source |
|---|---|---|
| All published experiments of the group use one strip of open length. Sheet choice and offcut tracking are named as industrial needs, "not part of this work". | stated | W04 section 2.7, H13 ch. 10 |
| Irregular sheets (offcuts) are handled with the inner-fit polygon and the line and arc NFP. | stated | H13 sections 7.3, 8.2 |
| The product nests onto any sheet shape including offcuts and scrap; a remnant is an exported nest imported again as a sheet. | stated | NF-faq, NF-remn |
| Ultra offers "best sheet size selection"; MyNesting finds "the most efficient combination of sheet sizes". | stated | NF-price, MN |
| How parts are divided between sheets and how a sheet size is chosen. | unknown | - |

### 3.9 Spacing, kerf, common cuts

| statement | mark | source |
|---|---|---|
| Spacing: the NFP of the shape with a circle of the spacing radius "guarantees that the minimum distance rule will be respected". | stated | H13 ch. 10 |
| Standard treats the part-to-part and part-to-edge gaps as minimums; Ultra keeps them exactly and can nest with zero spacing. | stated | NF-ultra, NF-price |
| Kerf, lead-ins, bridges and travel paths were left to the CAM system in the research; NestFab exports DXF or DWG only. | stated | H13 ch. 10, NF-cnc |
| Common-line cutting is an Ultra feature ("utilizing common cuts can reduce the cutting time"); a library product has "common-line and multiple cutting head features". | stated | NF-feat, NF-price, ES-home |
| How common cuts are found; nothing in the theses or papers. | unknown | - |

### 3.10 Time use and parallel work

| statement | mark | source |
|---|---|---|
| Design requirement of the research: "Deliver results quickly, i.e. in real time in front of a waiting end user". | stated | H13 section 1.2 |
| One layout (one decode of a sequence) takes 0.04 to 3.1 s in the 2013 implementation (C#, one core, NFPs generated beforehand); with the NFP it takes 0.07 to 12.6 s in the 2004 implementation. So a five-minute run is some hundreds to thousands of decoded sequences. | stated | H13 section 7.5, W04 table 9.3 |
| Both NestFab engines use all CPU cores; recommended hardware is 8 or more cores and at least 2 GB of memory per core; no GPU is mentioned. | stated | NF-ultra, NF-hw |
| Ultra often beats a Standard run of several tens of minutes after about 30 seconds, and reduces material by roughly 10 to 25 % against Standard. | stated (vendor claim) | NF-ultra |
| The command line runs a nest "for a set number of seconds". | stated | NF-v3 |
| Parallel work in the research is future work only: several searches at once under a controller, with a "shared pool of generated no-fit polygons". | stated | H13 section 10.2 |
| How the cores are used today (independent searches, shared NFP cache, portfolio). The memory advice per core suggests independent searches with their own data. | inferred | NF-hw |
| Independent benchmarks of NestFab or MyNesting. | unknown | none found |

## 4. What remains unknown

- Everything specific to the Ultra engine: its placement method, its search, any-angle rotation, exact and
  zero spacing, tiling and repeated nests, sheet-size selection, common cuts, the use of the cores.
- What the "further commercially sensitive developments" of the shared library were.
- Which placement method (grid in x, NFP vertices, non-greedy rule) ships, and the x resolution.
- Any measured comparison of NestFab against other nesting programs by a third party.

## 5. What the record implies, read against our solver

The published line of work answers the same questions as our constructive solver, differently:

| question | published approach of the authors | our solver before this work |
|---|---|---|
| unit of search | the whole sequence; a layout is decoded from it in milliseconds to seconds and the search runs "until stopped" | one construction with a beam over positions and parts; many seconds per construction on jobs with complex outlines; a handful of constructions per run |
| placement | deterministic leftmost-lowest position per part; later a controlled non-greedy choice | up to 32 positions per part and orientation, each fully validated, ranked by envelope measures |
| orientation | every allowed angle tried at each placement, cheapest kept | the same |
| geometry | exact lines and arcs, tolerance, no simplification | polygons on an integer grid, exact check of every placement; NFP built on outlines simplified within 1 mm that contain the exact part |
| NFP reuse | rotate-and-copy, (A,B) serves (B,A) | (A,B) serves (B,A); quarter-turn sharing is an option from the parallel branch |
| holes and gaps | by the rule itself | by the rule itself (vertices of the free region, cavity alignments) |
| several sheets | not in the public record | sheet by sheet, recombination of whole sheets |

The main difference is where the time goes. Their engine spends it on many cheap decodes of different
sequences; ours spends it on a wide look at positions inside one construction.

## 6. Diagnosis of our solver (baseline 6ebb223)

Two kinds of job were used: the twelve public strip instances of section 8, and a private industrial
multi-sheet job that is over capacity (not every part can be placed on the given sheets). The data and the
results of the private job stay on the maintainer's machine and are not part of this repository. The
findings below describe the solver; numbers are given where they come from public instances.

1. **The beam adds little for what it costs.** A construction with beam 8 and 32 positions per part costs
   more than ten times a greedy construction (beam 1, one position) and places only slightly more. A run of
   a minute then contains a handful of constructions, of which the first two (area orders) are the sensible
   ones.
2. **Where one construction spends its time** (profile): almost all of it inside the position query: the
   exact check of every proposed position, the repeated sorting of the candidate list for the "farthest"
   positions, polygon unions, NFP generation. With one position per query (greedy) the picture turns over:
   once the NFPs exist a query costs a fraction of a millisecond, and most of a short greedy run is
   first-time NFP generation.
3. **Random restarts do not escape.** Many greedy constructions with the existing randomised orders mostly
   repeat the same result. The order must be searched with a direction, not shaken.
4. **The sheets are unbalanced.** In area order the first sheets fill well and the last ones stay loose: the
   first sheets take the mid-size parts that the long parts on the last sheets would need as company.
5. **The result is chosen by part count**, so a construction that leaves out a few very large parts beats
   one that leaves out more small ones, although it places far less material. The parallel branch has an
   option for this (`area_first`).
6. **Extra angles alone do not help.** Small tilts of long parts as further allowed angles brought nothing
   under the beam: the rule that picks an orientation rewards a small envelope, not interlocking.
7. **Strips are packed along the wrong axis.** On the strip instance jakobs1 the solver reaches 26.5 %
   density (other solvers 89 %): positions are tried bottom row first and the score takes the smaller of the
   used width and the used height, so 25 parts form one row along the whole sheet (used length 925 against
   a lower bound of 245). This is a wrong objective for strips, not a geometric defect.

## 7. Hypotheses, ranked

| rank | hypothesis | basis | expected gain | cost and risk |
|---|---|---|---|---|
| 1 | **Search the layout through many cheap decodes.** Keep one placement sequence per sheet and a pool of unplaced parts; a move reinserts or swaps parts (within a sheet, between sheets, from the pool); only the changed tail of a changed sheet is placed again with the leftmost-lowest rule; positions are remembered per sheet state. Accept by placed area (or sheets and remnant when everything fits). | sections 3.3, 3.4 (the authors' published method, extended to several sheets); diagnosis 1 to 4 | over-capacity sheet jobs: a tenth to a quarter of a sheet more placed area at equal time; strips: 5 to 10 points of density | new code path beside the beam; needs the area objective |
| 2 | **Pack along a chosen axis.** Option to order positions column by column and to score the used length along x (or y). | diagnosis 7 | strips: from 26 % to a normal value on jakobs1, several points on the other strip instances; nothing on sheet jobs | small, optional |
| 3 | **A cheaper position query for the decode.** For a single leftmost-lowest position only the corners of the free region are needed; skip the scan rows and the repeated sorts, check lazily. | diagnosis 2 | 1.5 to 3 times more moves per second for hypothesis 1 | must not change existing results unless asked |
| 4 | **Non-greedy placement and orientation rules** as in the thesis (a position slightly to the right when it is much lower; allowance shrinking along the sequence). | section 3.3 | small: the author reports better averages in 61 % of cases and no new records | cheap to try once 1 exists |
| 5 | **Angles by part size** (two angles and tilt for long plates, more angles for small parts). | section 3.5, diagnosis 6 | uncertain; negative so far under the beam | NFP count grows with the square of the angles |

Not pursued here: pairs and tiling of repeated parts (section 3.7), because the public record does not say
how the vendor does it; common cuts and exact zero spacing (section 3.9), which change the cutting model,
not the search.

Work of the parallel branch that this branch does not repeat: failure memo, priority feedback, rebuilding of
the worst sheets, sheet refill, quarter-turn NFP sharing, the area-first objective, greedy-completion
selection.

## 8. Results

Everything in this section was measured on public strip instances or on generated jobs. Every layout was
checked against the original outlines with the independent validator; every run counted below was valid.
All runs use one thread. The private industrial job was the hard case throughout; its results are kept by
the maintainer and are not part of this repository.

### 8.1 What became of the hypotheses

| hypothesis of section 7 | what was built | kept? |
|---|---|---|
| 1 search the layout through many cheap decodes | `include/layout_search.hpp`, value 8192 of `NcParams.flags` | kept as an option; better than the beam on most jobs below, worse on some |
| 2 pack along a chosen axis | values 2048 and 4096 | kept as an option; it repairs jakobs1 |
| 3 a cheaper position query | corners of the free region, used by the layout search only | kept: more moves in the same time |
| 4 non-greedy placement and orientation rules | random wishes for orientation and corner, a second orientation rule (`NC_LS_WISH`, `NC_LS_RULE`) | no gain; left as switches that are off |
| 5 angles by part size | tilts of a few degrees as extra angles under the beam: no gain. Aligned rotations for parts drawn tilted, value 16384 | aligned rotations kept as an option |
| (new) simplification that keeps the shape | one-sided proxies, value 32768 | kept as an option |
| (new) forced entry of parts that stay out | `Config::layout_force`, `NC_LS_FORCE` | kept as a switch that is off: no clear gain on generated jobs (8.4) |
| (new) large parts first: more orientations for them, their groups chosen by tested sets | value 65536, `LayoutSearch::large_first` and `partition` | kept as an option that is off: a small gain on jobs made for it, none on the other generated jobs (8.5) |

### 8.2 Strip instances

Twelve public strip instances, 60 s, seeds 1 and 2, density in percent (mean of the two seeds). "before" is
the solver as this branch found it; the two other columns add the strip axis and the layout search.

| instance | before | strip along x (2048) | strip along x + layout search (10240) |
|---|---:|---:|---:|
| albano | 79.43 | 79.62 | 85.11 |
| dagli | 78.54 | 79.55 | 83.04 |
| fu | 79.52 | 80.04 | 87.76 |
| jakobs1 | 26.48 | 75.38 | 81.66 |
| jakobs2 | 68.92 | 68.92 | 74.22 |
| mao | 71.09 | 70.70 | 81.46 |
| marques | 82.19 | 81.98 | 87.25 |
| shapes0 | 58.08 | 58.25 | 64.35 |
| shapes1 | 58.76 | 59.29 | 67.34 |
| shirts | 79.78 | 79.78 | 85.20 |
| swim | 60.74 | 60.72 | 67.08 |
| trousers | 77.51 | 77.51 | 87.86 |
| **mean** | **68.42** | **72.65** | **79.36** |

72 runs, all valid and complete. The strip axis alone repairs jakobs1 and changes little elsewhere (better on
6 instances, worse on 3, equal on 3). With the layout search every instance is better than before and than
with the axis alone, by 5 to 10 points; the mean rises from 68.4 to 79.4 %. For comparison, the project's
strip benchmark with the same instances, tool and rules (60 s, one core, seeds 1 and 2) gave 82.7 % for
sparrow and 82.2 % for nest_physics: the distance to them shrank from 14 points to 3.

### 8.3 Generated sheet jobs

Twelve jobs from the generator of `tools/bench3dm/constructive_suite.py`, 20 s, seeds 100 and 101, area
first (value 512) in both columns. Score, smaller is better: for a complete layout the number of sheets
minus one plus the used share of the emptiest sheet; for an incomplete one 100 plus the unplaced area in
sheets.

| job | parts | beam (512) | layout search (8704) |
|---|---:|---:|---:|
| concave_1 | 34 | 1.2066 | 1.1899 |
| concave_2 | 34 | 1.1605 | 1.1604 |
| holes_1 | 25 | 1.2672 | 1.2672 |
| identical_1 | 36 | 0.8909 | 0.8273 |
| long_sheet_1 | 24 | 0.6984 | 0.6303 |
| multi_sheet_1 | 55 | 2.9815 | 2.8837 |
| multi_sheet_2 | 55 | 2.8975 | 2.7994 |
| multi_sheet_large_1 | 110 | 5.9112 | 5.9284 |
| over_capacity_1 | 18 | 100.6415 (13/13 placed) | 100.6326 (13/13 placed) |
| over_capacity_2 | 18 | 100.6015 (12/12 placed) | 100.5563 (13/14 placed) |
| rotations_1 | 36 | 1.2997 | 1.2572 |
| thin_1 | 26 | 0.8482 | 0.8555 |

48 runs, all valid. The layout search is better on 8 of the 12 jobs, equal on 2 (holes_1, and concave_2
within 0.0001) and worse on 2: multi_sheet_large_1 (110 parts on six sheets, where 20 s leave few moves per
part) and thin_1. On the two jobs with more parts than fit it leaves less area out, and in over_capacity_2
it places one or two parts more.

### 8.4 Forced entry on generated jobs with more parts than fit

Ten generated jobs on fewer sheets than they need, 20 s, seeds 100 and 101.

| job | parts | parts first (8192) | with forced entry | area first (8704) | with forced entry |
|---|---:|---:|---:|---:|---:|
| concave_1 | 34 | 100.0744 (29/29 placed) | 100.0774 (29/29 placed) | 100.0601 (31/29 placed) | 100.0632 (31/29 placed) |
| holes_1 | 25 | 100.0441 (24/24 placed) | 100.0441 (24/24 placed) | - | - |
| multi_sheet_1 | 55 | 100.8268 (50/49 placed) | 100.8582 (50/49 placed) | 100.7206 (43/41 placed) | 100.7206 (43/41 placed) |
| multi_sheet_2 | 55 | 100.7923 (50/50 placed) | 100.7892 (50/50 placed) | - | - |
| multi_sheet_large_1 | 110 | 100.9022 (104/104 placed) | 100.9022 (104/104 placed) | 100.6679 (100/88 placed) | 100.6856 (97/88 placed) |
| over_capacity_1 | 18 | 100.6063 (14/15 placed) | 100.6187 (14/14 placed) | 100.5956 (13/13 placed) | 100.5876 (13/14 placed) |
| over_capacity_2 | 18 | 100.6084 (14/15 placed) | 100.5939 (14/14 placed) | - | - |
| over_capacity_3 | 18 | 100.4393 (15/14 placed) | 100.4156 (15/15 placed) | 100.4173 (15/14 placed) | 100.3944 (15/15 placed) |
| over_capacity_4 | 18 | 100.5943 (14/14 placed) | 100.6091 (14/14 placed) | - | - |
| rotations_1 | 36 | 100.1421 (31/31 placed) | 100.1421 (31/31 placed) | - | - |

60 runs, all valid; the cells give the unplaced area in sheets plus 100 and the parts placed in the two
seeds. Parts first, the count decides: forced entry placed one part more in one job (over_capacity_3), one
fewer in two (over_capacity_1 and 2) and the same number in seven. Area first: better on two jobs, worse on
two, equal on one. A difference of one part in one seed is also what two runs of one configuration differ
by. There is no clear gain on these jobs, so forced entry is off by default.

### 8.5 Large parts first

The rule (value 65536, with 8192; described in `src/nest_constructive_cpp/README.md`). A part without an
angle list that covers at least a tenth of the sheet gets more orientations: the directions of its four
longest hull edges in four quarter turns, and a grid of ten degrees. Before the search these parts are
placed alone. If a greedy start does not place them all, the groups are chosen: sets of large parts are
tested on one sheet, the answers are kept, and an exact table over the subsets gives the best split into
sets that fit or are still open; the most doubtful set of that split is tested next, smaller sets first. If
the result holds more large parts than the usual start of the search, the search starts from it, never
gives a large part up and fills the sheets with the other parts; otherwise it runs as without the option.

Two unit tests fix what the rule is for (`tests/search_tests.cpp`): two bars that are longer than the
sheet and fit only diagonally, and six strips on two sheets that a greedy start groups wrongly (both high
strips on one sheet, where one low strip then stays out).

Paired runs of 20 s on one thread, the same search without the option in the other column (value 256,
which the option includes, on both sides). Scores as in 8.3.

Six generated jobs made for the rule (`tools/bench3dm/puzzle_jobs.py`): every sheet is designed from a few
large convex pieces with slanted cuts and some small ones, drawn in arbitrary rotations; the parts fill
82.5 % of the sheets. Parts first (24832 against 90112), seeds 100 to 103:

| job | sheets | parts | large | without | with | runs better / equal / worse | first phase |
|---|---:|---:|---:|---:|---:|---|---|
| puzzle_1 | 3 | 18 | 10 | 2.8971 | 2.9046 | 1 / 2 / 1 | 6 sets tested |
| puzzle_2 | 3 | 26 | 10 | 2.9081 | 2.8790 | 4 / 0 / 0 | 14 sets tested |
| puzzle_3 | 4 | 30 | 12 | 3.9225 | 3.9151 | 2 / 2 / 0 | a greedy start places all |
| puzzle_4 | 4 | 30 | 9 | 3.8493 | 3.8172 | 3 / 0 / 1 | a greedy start places all |
| puzzle_5 | 5 | 41 | 12 | 4.7894 | 4.7844 | 3 / 0 / 1 | 14 sets tested |
| puzzle_6 | 5 | 40 | 13 | 4.8716 | 4.8457 | 3 / 1 / 0 | 39 sets tested, 34 fit |

48 runs, all valid, and every run of both columns placed all parts. With the option the emptiest sheet
was used less in 16 of the 24 pairs, the same in 5 and more in 3; by job it is better on five and worse on
one, by 0.005 to 0.03 of a sheet. These jobs are completed without the option too, so they show a small
gain in the remnant and not a job that only the option completes.

The fourteen generated jobs of 8.3 and 8.4, area first (8960 against 74240), seeds 100 and 101:

| job | parts | large | without | with |
|---|---:|---:|---:|---:|
| concave_1 | 34 | 0 | 1.1731 | 1.1731 |
| concave_2 | 34 | 0 | 1.1692 | 1.1692 |
| holes_1 | 25 | 4 | 1.2672 | 1.2672 |
| identical_1 | 36 | 0 | 0.8193 | 0.8193 |
| long_sheet_1 | 24 | 0 | 0.6245 | 0.6239 |
| multi_sheet_1 | 55 | 10 | 2.9265 | 2.9360 |
| multi_sheet_2 | 55 | 10 | 2.7963 | 2.7999 |
| multi_sheet_large_1 | 110 | 20 | 5.8794 | 5.8703 |
| over_capacity_1 | 18 | 15 | 100.5975 (13/13 placed) | 100.5967 (14/13 placed) |
| over_capacity_2 | 18 | 15 | 100.5532 (13/13 placed) | 100.5788 (12/13 placed) |
| over_capacity_3 | 18 | 14 | 100.3974 (15/14 placed) | 100.4108 (15/14 placed) |
| over_capacity_4 | 18 | 14 | 100.6048 (13/13 placed) | 100.5906 (13/14 placed) |
| rotations_1 | 36 | 0 | 1.2667 | 1.2667 |
| thin_1 | 26 | 0 | 0.8482 | 0.8482 |

56 runs, all valid. 17 of the 28 pairs are identical, 4 are better with the option and 7 worse, each by at
most 0.05 of a sheet or one part; by job six are equal, four better and four worse. Six jobs have no large
part. In holes_1 and the multi_sheet jobs a greedy start places all large parts, and in the over_capacity
jobs most parts are large and too many for the grouping step, so the option has nothing to settle; what
differs there is the time the first phase takes and the timing of the runs (long_sheet_1 has no large part
and still differs in one seed). No gain and no clear loss on these jobs.

On the strip instances of 8.2 every part comes with an angle list, so no part gets extra orientations: with
fixed work (two restarts, seed 1, 10496 against 75776) jakobs1, shapes0, fu and albano gave the same
density with and without the option. The other options are not touched: with fixed work the final build
gives the same placements as the build before this option in seven runs on five generated jobs (values 0,
8704, 10240 and 25088).

The first version fell back to the moves of the main search where the grouping step does not apply. On the
over_capacity jobs that took a third of the search time and made all four worse (20 s, two seeds), so the
fallback is removed: there the greedy result stands and the search runs as without the option. Other
variants of the rule (the first phase by moves alone, other grids, extra orientations for the other parts,
a hold that ends early) were judged on the private job only and are not reported here.

Where it loses: the first phase takes up to 30 % of the search time, and the hold decides which parts stay
out when a job does not fit. The large parts are placed, and several smaller ones may stay out instead, so
the number of placed parts can be lower than without the option. For a job that is counted by parts,
measure before turning it on.

### 8.6 What did not help

- More beam width, more positions per part, random restarts: a few expensive constructions that end alike
  (section 6).
- Tilt angles as extra orientations under the beam.
- The same-shape follow rule of the layout search: against no rule it won on 1 of 12 generated jobs, lost on
  7 and tied on 4; off by default.
- A kick (one large random change) after a stall, random wishes for orientation and corner, quarter-turn NFP
  sharing together with the layout search, other temperatures, cooling rates and squared-fill weights: no
  gain in our runs; all left as switches that are off.
- Exact outlines instead of proxies: on outlines with many vertices the first NFPs take most of a short
  run, and the layout search then makes too few moves to matter.
