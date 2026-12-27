finished

**Do not merge: the rule is not met, so the prototype on this branch was not made ready.** No test suite was run on it.

## A real time limit for Constructive: not adopted

31 public jobs of `dev` and `few`, 3 seeds, 10 and 20 s, Constructive, one thread. 186 rows a side, no failed run, every layout valid.

| | 10 s | 20 s | rule |
|---|---|---|---|
| median of the paired differences | 0.00 | 0.00 | not below -0.2: met |
| jobs with more sheets in the median | `hides5`, 11 to 12 | none | none: **not met** |
| mean difference in points | +0.29 | -1.77 | reported only |
| worst job | `hides5` -6.33 | `gardeyn2` -33.48 | reported only |
| processor time in the mean, before / with the limit | 11.3 / 9.9 s | 21.0 / 19.1 s | reported only |
| longest solve, before / with the limit | 21.7 / 14.4 s | 38.1 / 20.8 s | reported only |
| solves more than 10 % over the time, of 93 | 21 / 3 | 21 / 0 | reported only |
| parts left out in all rows | 1 / 9 | 0 / 0 | reported only |

- `hides5` at 10 s needs the overtime: about 21 s before, 13 to 14 s with the limit, and then 2 to 4 of its 58 parts are left out.
  With the limit it still runs 30 to 40 % over the time.
- The losses at 20 s are on strips: `gardeyn2` (two seeds 80 to 30 points), `gardeyn9` (80 to 69, it took 36 to 38 s before), `deer_2` (53.8 to 44.7,
  all seeds). `deer_2` and `gardeyn2` used no overtime before. A likely cause, not examined: the solver gets 75 % of the time first and then goes on.
- Repeated once, not counted (`repeat_old.jsonl`, `repeat_new.jsonl`): `hides5` (new side), `deer_2` and `gardeyn2` (seed 2, both sides). The losses came back.
- The two `wood` jobs of the set (`few`) are not public and were skipped. More jobs could not have turned the result: one job with more sheets is enough.
  For this `score_limit.py` asks for 186 rows instead of 198, changed before the first row.

Recommendation: do not merge the prototype. The limit holds well at 20 s, but costs a sheet on one job and much length on some strips.

The measuring kit is in `cloud/` of the branch `work/automatic`.
