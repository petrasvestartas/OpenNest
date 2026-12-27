# Batch test: finish sooner, same cases, same checks

Temporary folder: remove it before the branch is merged. Branch `batch-test-time`, from eba71f86. State: finished, see RESULT.md; the open points below are answered there.

## Goal
`src/opennest_core/tests/batch_sheets_test.py` ("batches on their sheets") took 3604 s of the 4469 s of the full test (`--full --jobs 2`, loaded computer). It should finish sooner with the same cases and checks, and still fail on the faults it was written for: the engines of d14f120a, the state before 4004398e (attempts did not know the margin; sheets not numbered in the order they are filled).

## Conditions
- Full test: improvement of whole layouts (`layout_search`) ON for all four margins (margin, spacing) = (0, 4), (10, 0), (10, 4), (-1, 8). One margin only is less coverage and was refused. Quick set: one margin is enough.
- Allowed: one test per solver side by side, further split by margin so that `--jobs` helps, smaller jobs with the same edge conditions, one construction (`restarts=1`) for Constructive if the old state still fails.
- No case and no check dropped. The report says plainly what the original full, new full and new quick versions cover.
- One thread, jobs capped (5 GB, nice), no busy waiting. Not part of the running release.
- Commits: `[skip ci]`, plain messages, no mention of assistants, no co-author lines. No push without order. Style: simplest solution, small functions, comments say why, 120 columns in C++/C#.

## Done in this branch
- Test: arguments `--quick` and `--solver NAME`; `restarts=1`; layout improvement for all margins in full, for margin 10 in quick.
- Test, untested: 2 copies of each part instead of 3 (`COPIES`), and smaller sheets: 480x330 / 360x250 / 250x400, for two sets 480x330 / 400x290 / 330x360 (before 600x400 / 450x300 / 300x500 and 600x400 / 500x350 / 400x450). Intended: a batch still needs two or more sheets.
- `tools/run_tests.py`: one test per solver.

## Figures (engines of eba71f86, one core, ORIGINAL sheets and 3 copies)
All rows measured were right. No clock is involved: the test sets 3 restarts, so everything ends by work.

| Solver | any order, 1 / 2 / 4 batches | strict order, 1 / 2 / 4 | total |
|---|---|---|---|
| OpenNest2 (test as it was) | 36.6 / 254.1 / 538.7 s | 5.3 / 20.9 / 52.9 s | about 908 s |
| Constructive (`restarts=1`, layout improvement on) | 68.2 / 442.5 / 956.9 s | 0.5 / 1.2 / 2.0 s | about 1472 s |
| Collision | stopped before the end, no total | has no order | - |

- `fewer_sheets` 0 and 1 cost Constructive the same time.
- Constructive, one case with 2 batches: 7.2 s with layout improvement, 2.2 s without.
- 2 copies on the ORIGINAL sheets, Constructive, 2 batches: 7 of 8 cases run, all right, 4 sheets for 2 batches, 11 to 19 s each on a loaded core.

## Open
1. Does the new test fail on d14f120a on the same rows as the original test? NOT KNOWN: neither has been run on d14f120a in this round. If a row that the original catches is missed, go back to the original sheets and copies and only split.
2. Do all cases of the new test pass on eba71f86, and does each batch use two or more sheets?
3. Is one construction enough for Constructive on the old state?
4. Times of the new test per solver; Collision of the original.
5. Split by margin (for example `--margin`) for the slow solvers, set from the times. The strict rows use margin 10 only: they must run exactly once.
6. Run the tests through `tools/run_tests.py`, quick and full, commit, report.

## Commands
From the root of the repository; `$W` is a folder outside of it.

    git worktree add --detach $W/old d14f120a
    git worktree add --detach $W/new eba71f86
    for v in old new; do
      for e in opennest_cpp nest_physics_cpp nest_constructive_cpp; do
        cmake -S $W/$v/src/$e -B $W/b_$v/$e -DCMAKE_BUILD_TYPE=Release && cmake --build $W/b_$v/$e -j2
      done
      mkdir -p $W/lib_$v
      find $W/b_$v \( -name nfp_nest.so -o -name nest_physics.so -o -name nest_constructive.so \) -exec cp {} $W/lib_$v/ \;
    done

    # every case on its own, with its time and the sheets used; NFP_THREADS=2 as in run_tests.py: with 1 no attempts run side by
    # side and the margin fault of d14f120a does not show
    NFP_THREADS=2 python -B cloud/cases.py $W/lib_old src/opennest_core/tests new_on_old.jsonl
    NFP_THREADS=2 python -B cloud/cases.py $W/lib_old $W/new/src/opennest_core/tests original_on_old.jsonl

    python tools/run_tests.py --only "batches on" --jobs 2
    python tools/run_tests.py --full --only "batches on" --jobs 2

