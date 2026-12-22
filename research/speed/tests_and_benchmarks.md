# Tests and benchmarks

Measured on 2026-12-22 with two cores of a shared, busy machine (load 30 to 40).

## One command

| Command | Time without the build | What |
| --- | ---: | --- |
| `python tools/run_tests.py` | 52 s | every test, fewer seeds |
| `python tools/run_tests.py --full --base integration` | 281 s | every test, all seeds, and the comparison with the base |

The first build takes one to three minutes with two compiler processes; later builds only what changed.

To see whether the quick set notices faults, five were planted one at a time: every fifth part moved by 0.5, results
that depend on the clock, a wrong shortcut in the curve measurement, a missing offset in 3D, a spacing 5 % too small. All five
were caught. Five faults are a spot check, not a measure of how many the set finds.

The quick set is no basis for a decision about quality: that still needs at least five seeds and several jobs.

## Where the time went

| Test | Before | Now, quick | Reason |
| --- | ---: | ---: | --- |
| input order against base (756 solves) | 187 s | 69 to 76 s, 252 solves | solving; three seeds, one in the quick set |
| the same, all seeds | 187 s | 129 to 146 s | two processes, and see below |
| input order, validator | 23 s | 20 s | a new Python with numpy for each of 56 layouts |
| input order, repeat | 21 s | 18 to 23 s | solving, three runs each |
| 3D jobs, all seven | 202 s | 3.3 s | the engine itself is faster |
| collision defects | 17 s | 25 to 27 s | solving; the later value has more cases and load |
| layout validity sweep | 15.6 s | 11 s, fewer jobs | solving; checking takes 0.1 s |

Three findings:

- "One thread" was not one thread. With `NFP_FORCE_SERIAL` alone the NFP engine still starts threads for each step,
  about 4300 for three solves. With `NFP_THREADS=1` the same cases took 8.1 s instead of 16.4 s. The input order test
  now sets it. A lasting pool of threads in the engine would help users too (proposal for `speed-nfp`).
- The sweep for invalid layouts printed them and still ended with success. It now fails.
- Tests that lack a package were easy to miss. They are listed as NOT RUN, and the full set then does not pass.

## Proposals for files on other branches

| File | Finding | Proposal |
| --- | --- | --- |
| `tools/validation/run_suite.py` | 13 cases, one seed: 123.0 s, of which solving 122.1 s, checking 0.7 s | nothing to gain in the tool; use fewer cases for daily work |
| `tools/sota_bench/strip_bench3.py` | a new process per run: about 0.6 s of start and reading besides the solve | fine for solves of seconds; keep, it isolates crashes |
| `input_order_test.py`, validator part | one process per layout | call `layout_validator.main` in the test once the validator is on the same branch |
