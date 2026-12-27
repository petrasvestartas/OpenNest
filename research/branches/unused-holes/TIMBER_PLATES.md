# 16 timber plates: what the step gains, and a lead

Added from outside: `src/cpp/core/tests/timber_plates_test.py` with its data, 26 s. Spacing and margin 10 mm.

## The step alone (the test, seeds 1 to 4, no slots, distance built into the outlines)
5000 x 2000: 3 -> 2 sheets with every seed. 3500 x 2000: 4 -> 3 with every seed.

## The whole solve, plates with their slots, 60 s typed, runs that end with 2 (5000) or 3 (3500) sheets
Two orders of the parts. Code of this branch at 133227a. No run was worse than on the solvers of `work/uv-atlas` ("before").
| | before | this branch |
|---|---|---|
| Collision, 5000, seeds 1 to 4 | 2 of 8 | 5 of 8 |
| Collision, 3500, seeds 1 to 4 | 0 of 8 | 4 of 8 |
| Constructive, both sizes, seeds 1 and 2 | 0 of 8 | 4 of 8 |
| OpenNest2, both sizes, seeds 1 and 2 | not run at 60 s | 3 of 8 |

- With 20 s typed Collision gives the same sheets as before: the step gets no time, or too little.
- Without a typed time the misses stay, so the time is not the reason for them.

## The slots are not the reason
An earlier version of this note suspected the slots of the plates. With more runs that was wrong: without holes that no part fits into,
OpenNest2 found the best layout in 13 of 32 runs, with them in 14 of 32.

## The seed is: a few tries instead of one (branch `work/unused-holes`)
One short search of the step succeeds or not depending on its seed; the layout it starts from makes no difference. With up to four more
seeds all of 32 runs succeeded. So the step now tries up to 5 seeds when the parts cover 70 to 80 % of the sheets it aims at.

Runs with the best layout, 60 s typed, two orders of the parts, both sheet sizes:
| | one try | up to 5 tries | mean time |
|---|---|---|---|
| OpenNest2, seeds 1 to 4 | 7 of 16 | 16 of 16 | 13 -> 16 s |
| Constructive, seeds 1 and 2 | 4 of 8 | 8 of 8 | 40 -> 31 s |
| Collision, seeds 1 to 4 | 9 of 16 | 13 of 16 | 40 -> 40 s |

The 18 jobs of `run_jobs.py new 1`, on which nothing was tuned: 109 sheets as before, no job better or worse, all valid. The step takes
325 s of processor time instead of 135 s: five jobs with 74 to 80 % need about 40 s more each and gain nothing.
So the gain is shown on the plates only. A lower limit than 80 % would save a part of that time; it was not tried, not to tune on these jobs.
