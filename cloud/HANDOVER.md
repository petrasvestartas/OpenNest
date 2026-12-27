# Two measurements: Automatic, and a real time limit for Constructive

The branch is temporary and never merged. No measured row exists yet. Use only the jobs named here; the `held` and `few_held` jobs of
`tools/bench3dm` stay closed. Do not change a rule, a job or a seed after the first row.

## Goal
1. **Automatic** (`ON_SOLVER_AUTOMATIC`, `src/opennest_core/automatic.h`, `NestJob::solve_automatic`): a quick OpenNest2 search, then Collision
   where one sheet is enough and Constructive where it is not. Question: is it better than the best single solver for each kind of job, at
   equal processor time? If that is not proven, it is not worth a fourth choice.
2. **Limit**: Constructive with typed seconds. The search for exact rows still comes on top on jobs with many parts per sheet, up to as long again.
   `constructive_limit.diff` gives the solver 75 % there, the search what is left, and the solver goes on with the rest.

## Preparation (Linux, gcc, cmake, Python 3.12, numpy, shapely; from the repository root)
```bash
build() {  # source folder, library folder
  for e in "nfp nfp_nest opennest_cpp" "physics nest_physics nest_physics_cpp" "constructive nest_constructive nest_constructive_cpp"; do set -- "$1" "$2" $e
    cmake -S "$1/src/$5" -B "$1/build/kit/$3" -DCMAKE_BUILD_TYPE=Release && cmake --build "$1/build/kit/$3" -j4 --target "$4" || return 1
    mkdir -p "$2" && cp "$1/build/kit/$3/$4.so" "$2/" || return 1
  done; }
python3 cloud/x_col.py && build . cloud/lib; git checkout src/opennest_core/nest_solve.cpp
git worktree add --detach ../limit_old eba71f86 && build ../limit_old cloud/lib_old
git worktree add --detach ../limit_new eba71f86 && git -C ../limit_new apply "$PWD/cloud/constructive_limit.diff" && build ../limit_new cloud/lib_limit
cd cloud
python3 fetch.py && python3 jobs.py | tail -1            # ends with 44
cat $(ls new/*.json | LC_ALL=C sort) | sha256sum          # 87ed59924f17a1ca185d2c26abe09df9a9d042fcd43eda07513db7db823c5f07
python3 ../tools/bench3dm/bench.py fetch --instances dev,few --data bench_data
```
If the sum differs, compare the downloads first and report it; do not go on with other jobs.

Check before the long run: `NOWAIT=1 python3 run.py check.jsonl new/g_curved_one.json 1 A,O,C,K,D,E 10 1` gives six valid rows. `cpu` of A, O, D and E is about
10 s, C and K may be higher. The clock is the processor time (`bench.preload()`, repaired in c05ac4ad), one thread and one core for each run.

## Runs (in `cloud/`; P = processes, at most the number of real cores)
Finished rows are kept: the same command goes on after a stop. Save the `.jsonl` files often.
Add only `*.jsonl` by name; `pub`, `new`, `bench_data`, `lib*` and `__pycache__` are not committed.
```bash
export NOWAIT=1; J=$(cat new/list); P=4
python3 run.py big.jsonl $J 1,2,3 A,O,C,K,D,E 20 $P
python3 run.py big.jsonl $J 1,2,3 D,E 10 $P
python3 score.py big.jsonl
python3 run.py big.jsonl $J 1,2,3 A,O,C,K,D,E 40 $P
python3 run.py big.jsonl $J 1,2,3 D,E 20 $P
python3 score.py big.jsonl

D=$(python3 -c "import sys; sys.path[:0]=['../tools/bench3dm','../tools/validation']; import bench_jobs; print(','.join(i['name'] for i in bench_jobs.select('dev,few')))")
LIB=lib_old   python3 run.py limit_old.jsonl $D 1,2,3 K 10,20 $P
LIB=lib_limit python3 run.py limit_new.jsonl $D 1,2,3 K 10,20 $P
python3 score_limit.py limit_old.jsonl limit_new.jsonl
```
Together about 17 hours of processor time: 5 for the 20 s half of Automatic, 9 for the 40 s half, 2 to 3 for the limit.

| Variant | Solve |
|---|---|
| A | Automatic, `time_limit` for everything |
| O | OpenNest2, as many attempts as the time allows |
| C, K | Collision, Constructive with the default search for exact rows, which may run over the time |
| D, E | the same without that search (`exact_fit` 0), within the time |

`X_COL` (set by `one.py` for C and D) makes Collision alone end by the time and use all of it, as inside Automatic. It exists only in the test build.

## Rule for Automatic, fixed on 2026-12-27 before any row
* Points = `filled` of `bench.measure`, mean of the 3 seeds for each job. Kind of a job: one sheet when the median of the sheets over all single
  solvers and seeds is 1, else several sheets.
* Opponent: for each kind and time the single solver (O, C, K, D, E) with the highest mean on these jobs, among those whose mean processor time is
  at most 1.1 times the time. It is chosen from the same rows, which favours the opponent.
* Worth a fourth choice only if, over all jobs, Automatic minus the opponent has a 95 % interval (bootstrap over jobs) above 0 at 20 s, its mean is
  above 0 at 40 s, it needs no more sheets in total at either time, and every layout is valid.
* Otherwise: not worth it. Say so plainly.
* Reported beside it, not part of the rule: each kind alone, each solver for all jobs, C and K with their real time, the pair D + E at half the time
  each, the worst jobs, parts left out, and which solver Automatic took (`msg`).

The rule for the limit is in `limit_rule.txt`; `score_limit.py` applies it.

## Known, not to be measured again
* The rule "one sheet Collision, several Constructive" and the 40 s for a second solver come from 32 other jobs, engines called directly.
* Rows made before c05ac4ad through `on_nest_solve` under the processor clock had about half the solving time and do not count.

## Open in the code, only if the measurement speaks for it
* `solve_automatic` is one long function: split it.
* `nest_physics_capi.h`: the comment of `time_budget_secs` has to name `iter_mode` 2, and `np_nest_ex` does not exist.
* Tests are missing: a list of angles and a strip take Constructive alone; `iter_mode` 2 uses its time; a typed time of Constructive holds on a job
  with many parts per sheet.
* `FIRST_PASS` in `driver.hpp`: its 0.2 points were measured with half the solving time.
* Without a time limit, Automatic with Constructive ends by the clock (10 s): the same seed can then give another layout.
* The full tests have not run on this branch.
