## E17. Coarse first steps again, on today's engine  -> REMOVED, switch `NP_EXPL_STEP0` too

Question: do larger first steps pack better at equal processor time? The conditions were fixed before any result: mean
paired gain at least +0.3 points of filled material with the 95 % interval above 0 (bootstrap over the jobs, seeds
averaged), processor time at most +5 %, no job with more sheets or more parts left out in the median of its seeds, all
layouts valid. Seeds 1 to 3, one thread, limits of work only, `tools/bench3dm/bench.py` measure and check.

Choice on 31 development jobs (24 of `dev`, 7 public ones of `few`): first step 1, 2 or 4 %, in every pass (S) or only in
a pass that starts without a layout (F), each with fewer iterations so that the time stays the same. All of them gained
0.6 to 1.6 points. F with 2 % was best or level with the best everywhere, with 0.85 of the iterations for all budgets.

Confirmation, once, on 44 other jobs:

| iterations | variant | gain [95 % interval] | time | jobs with more sheets | conditions |
|---|---|---|---|---|---|
| 500 | F 2 % x 0.85 | +1.09 [+0.44, +1.82] | 0.956 | none | met |
| 1000 | F 2 % x 0.85 | +1.18 [+0.55, +1.92] | 0.973 | none | met |
| 1000 | F 2 % x 0.9 | +1.04 [+0.38, +1.79] | 0.969 | none | met |
| 2000 | F 2 % x 0.85 | +0.75 [+0.01, +1.44] | 1.013 | 1 | not met |
| 4000 | F 2 % x 0.85 | +0.43 [-0.13, +1.06] | 1.066 | none | not met |
| 4000 | F 2 % x 0.8 | +0.46 [-0.04, +1.04] | 0.998 | none | not met |
| 4000, whole solve | F 2 % x 0.85 | +0.40 [-0.15, +1.02] | 1.063 | none | not met |
| 4000, whole solve | F 2 % x 0.8 | +0.52 [+0.00, +1.12] | 0.999 | none | not met: the engine alone fails |

Repeated on the main of the same day (f987c889, all passes run on one sheet), the rule F 2 % x 0.85: 500 iterations +0.55 [+0.08, +1.08], 1000 iterations
+0.37 [+0.11, +0.70], time 0.96 and 0.98, conditions met. But the test `whole solve` needed a second sheet for 45 equal parts, and 10 jobs of equal parts that
nearly fill a sheet, 6 seeds, needed one more sheet in 4 of 60 runs with 500 and 3 of 60 with 1000 iterations, never one less. So it was left out.

A trap for later measurements: fewer than 500 iterations switch the engine to its preview (12 inner circles, 4 attempts),
so a variant with fewer iterations must not be asked for through the interface at 500.
