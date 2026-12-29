---
name: review
description: Reviews a change of the C++ solvers, the C interfaces or the plug-ins before it is merged, and corrects it - same layouts, clear structure, minimal comments, tests. Use it for "review this", "clean this file", "is this ready", and before every pull request or push to main.
---

# Review

```
review the change                 the diff against main: report and correct
review src/cpp/core/cutting/kerf.cpp      one file, no change of behaviour
review read-only                  report only
```

Read first: [the style of the code](../../../DEVELOPING.md#style-of-the-code) and
[change a solver](../../../DEVELOPING.md#10-change-a-solver). This page says what to check, in this order.

## 1. Is it the right change?

- It changes the function that is wrong. No wrapper, second version, flag or special case beside it.
- What it replaces is deleted in the same change: functions, options, comments, tests of the old way.
- It is as small as the problem. No options, layers or hooks for later.
- Rules, defaults and calculations are in C++, once. C# and Python convert data and show results.

## 2. Is it correct?

- A clean-up gives the same layouts, to the last digit. Prove it with old and new builds and the same seeds.
- Another result needs numbers: the fair test in `tools/bench3dm`, several seeds, more parts placed or fewer sheets.
- Parts do not overlap, keep their distance, and turn only by the angles they may have.
- The same seed gives the same layout with any number of threads. A solve ends by its work, not by the clock.
- C functions and their structures only grow. A new option exists in every interface, or the pull request says why not.

## 3. Is it safe?

- Every loop that repeats until something is reached also has a largest number of rounds.
- Sizes and pointers from outside are checked where they come in. No exception leaves a C function.
- Memory belongs to containers and smart pointers. No `new` and `delete`, no unprotected state shared by threads.
- Results of functions that can fail are looked at.
- No compiler warnings on Windows, macOS and Linux.

## 4. Can it be read?

- A function has one task and about 60 lines at most. Otherwise split it where a block would need a heading.
- One sentence with `///` above every type and every function whose name does not say it all, after a blank line.
  It says what the thing is or does: no history, no reasons, no measurements. Read the function before writing it:
  a wrong sentence is worse than none.
- Fields: one per line, with a short comment on the right where the name is not enough.
- C interface: also units, what 0, below 0 and null mean, and what is returned.
- Inside a function a comment only says why. Delete what repeats the code, and code that is commented out.
- Arguments, blank lines, names and types as in the style.

## 5. Is it tested?

- A repaired fault has a test that fails without the repair.
- `python tools/run_tests.py`: no failure, no warning, and `NOT RUN` is explained.
- `python tools/format_code.py --check`, `python tools/check_docs.py` and `python tools/check_files.py`.
- `CHANGELOG.md` has a line when users notice the change.

## Report

Short, one line per finding: `file:line`, what is wrong, what happens because of it, corrected or open.

```
Layouts   same in 240 of 240 jobs, or the table of the fair test
Faults    ...
Style     ...
Tests     what ran, with the numbers
Open      what was not checked
```

Never write that something works when it was not run.
