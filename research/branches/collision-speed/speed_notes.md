## Edges four at a time, outlines kept, an earlier end, 2026-12-27

Five public jobs with the default 4000 iterations, one thread, profiled with `perf`. Before: outline against outline and
`Polygon::edge` 8 to 29 % of the time, preparing the obstacles near a part 5 to 10 %, asking the quadtree 11 to 14 %.

| Step | Engine time |
| --- | ---: |
| The edges of a part lie in flat arrays, once per pose; those beside an obstacle are left out four at a time | -7.8 % |
| What the tests need of an obstacle (edges, large circles) is kept until it moves, not made again for every part; the sum over the small circles runs four at a time | -7.3 % |
| With three or more collisions, all certain, the quadtree is only asked in which order it finds them: the search ends with the last one | -5.5 % |

Steps 1 and 2 were measured with 1000 iterations on the two largest jobs, step 3 with 4000 on all. All three together, old
and new in turn, best of three, seconds of processor time without the exact-fit search:

| Job | Before | After | Ratio |
| --- | ---: | ---: | ---: |
| swim | 2.48 | 2.18 | 0.88 |
| gardeyn9 | 6.05 | 4.47 | 0.74 |
| bins_trousers | 15.29 | 13.89 | 0.91 |
| three_sheet_sizes | 51.11 | 36.89 | 0.72 |
| hides1 | 56.05 | 49.27 | 0.88 |
| geometric mean | | | 0.82 |

Same layouts: 75 jobs with 500, 1000 and 2000 iterations, 225 of 225; Fit 1, 2, 3 and three starts on three jobs, 12 of 12.

Tried without enough gain, not kept: a second, tighter bound for deep overlaps of the large circles (none: the many small
circles make up the loss), boxes of the obstacles four at a time (1.6 %), points transformed two at a time (0.5 %), edges
that touch no box left out of the quadtree search (0.6 %). What is left is spread out: the exact sum over the circles
4 to 14 %, updates of the quadtree about 8 % in four functions, the bound of the large circles 2 to 8 %.

