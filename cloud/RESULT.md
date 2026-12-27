in work

# Automatic, after the 20 s half: the rule is not met

The rule needs all of its conditions, so the 40 s half, which is still running, cannot change this. 44 jobs, 3 seeds, 1056 rows, no failed run, every layout valid.

| 20 s | Automatic | best single solver of the kind | difference, 95 % interval |
|---|---|---|---|
| all 44 jobs, points | | | +0.08 [-0.39, +0.61]: not above 0 |
| several sheets, 26 jobs | 70.34 | OpenNest2 70.14 | +0.20 [-0.17, +0.58] |
| one sheet, 18 jobs | 77.40 | Collision 77.49 | -0.09 [-1.10, +1.13] |
| sheets in total (mean of the seeds) | 113.0 | 112.67 | more: not met |

All numbers are in `score_20s.txt`, the rows in `big.jsonl`.

Still running: the 40 s half, then the limit for Constructive. The two jobs of the source `wood` are not public and are skipped, so the limit is
measured on 31 jobs (186 rows a side, not 198).
