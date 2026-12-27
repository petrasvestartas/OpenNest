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

## Lead: the small slots
OpenNest2, no typed time, seeds 1 to 4, sheets used:
| | 5000 x 2000 | 3500 x 2000 |
|---|---|---|
| as they are, 8 plates with 8 slots each | 3 3 3 3 | 3 4 3 3 |
| the same without slots | 2 2 3 2 | 3 3 3 3 |

No plate fits into a slot, so the slots should not matter. Not proven: few runs, and the reason was not looked for. A first try could be
to leave out holes in which no part of the job fits.
