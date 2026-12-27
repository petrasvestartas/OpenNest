# Second idea: the search for sheets of up to 18 parts

Written before any run.

**Where sheets are still missing.** Of the 25 public few-parts jobs (7 of the set, 18 new ones) 8 need one sheet more than their
known best. 7 have curved strips and a needed fill of 74 to 82 %; there a try of six times the work found nothing either. The eighth,
`new_straight_213`, is not searched at all: it has 13.1 parts per sheet's worth of area, and the search starts only up to 13.
Its sisters with 12.6 to 12.8 parts reach their known best.

**Idea.** `MOST_PARTS` 18 instead of 13. Nothing else.

**Jobs.** All with equal sheets and 13 to 18 parts per sheet's worth of area: of the generator (straight strips on 5 sheets, seeds 401 to 460)
and of the public development set (`bins_swim`, `bins_shirts`, `bins_mao`). OpenNest2, any angle, three seeds.

**Rule.** It stays when all of this holds:
1. at least 5 % fewer sheets in total than with 13,
2. still fewer sheets in total than with 13 when OpenNest2 gets the same processor time as more generations,
3. no run with more sheets or parts left out than with 13, every layout valid,
4. no kind of job (strips, bins) without any gain; otherwise the limit would have to be set for one kind only, which this test does not show.

---

# Result (after the runs, rule unchanged)
9 jobs, 3 seeds, 27 runs a row. Rows: `cloud/results/second_idea.jsonl`. Tested on the sources before main moved them; the only difference in
the engines is the one constant.

| | Sheets | Processor time |
|---|---|---|
| up to 13 parts, as now | 153 | 115 s |
| the same with more generations, about the same time | 150 | 692 s |
| up to 18 parts | 135 | 793 s |

| Job | 13 | 13, same time | 18 |
|---|---|---|---|
| straight strips 407, 408, 430, 448, 451 | 6 | 6 | 5 |
| straight strips 438 | 5 | 5 | 5 |
| bins_shirts | 9 | 8 | 8 |
| bins_swim | 5 | 5 | 5 |
| bins_mao | 2 | 2 | 2 |

All seeds of a job gave the same number. All layouts are complete and valid.
1. 11.8 % fewer sheets (5 % asked): yes. 2. Fewer than OpenNest2 with the same time (135 against 150): yes. 3. Nothing worse: yes.
4. Strips and bins both gain over 13: yes, but the bins only on `bins_shirts`, and there more generations of OpenNest2 give the same sheet.

**The rule is met.** What it costs: a job of 13 to 18 parts per sheet takes about 25 seconds longer by default, up to 52.
Weak points: the strips come from one generator, and the gain holds for long parts; for compact parts there is no sign of one at equal time.
"The same time" was 13 % less than what the search took. Not tested: Collision and Constructive as the first solver, typed times.
If it is taken over: the texts that say "about 13 parts" (header, C#, docs, option texts) have to say 18, and the full tests have to run.
