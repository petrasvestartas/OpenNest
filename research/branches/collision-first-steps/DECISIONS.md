# Decisions, written before stage 2 and stage 3 were run

1. 500 iterations: with a factor below 1 the caller asked for fewer than 500 iterations, and there the engine changes to its preview
   (12 inner circles, 4 attempts). Those rows compared two things at once. They are kept apart (`stage1_500_preview_not_comparable.jsonl`)
   and the variants were run again with `@`: the engine takes fewer iterations after it has decided about the preview. For 1000
   iterations and more `*` and `@` give identical layouts (10 of 10 compared).
2. The factors were corrected once with the processor times of three seeds, before the density was looked at (stage1b.sh). The third round
   (stage1c.sh) was planned AFTER the density of the first two rounds was known.
3. Choice by the text of RULES.txt (best mean gain with time at most +5 %): step 0.02 only in a pass without a layout, factor 0.85 for 500,
   0.9 for 1000, 0.85 for 2000, 0.8 for 4000. (500: S0.02@0.85 is level with it; F is taken because it is the choice everywhere else.)
4. Four factors are no rule for an engine. One factor for all: 0.85 (`F0.02@0.85`), the largest that keeps the time of all four.
   This departs from RULES.txt. To make it no easier: for 1000 and 4000 the variant of point 3 runs in stage 3 as well, and the
   engine gets the rule for a number of iterations only if BOTH pass all conditions of RULES.txt.
5. `few_cut_10` needed more sheets in the median of three seeds with `F0.02@0.85` at 1000 and 4000. By the text this would count against
   it in stage 3; no exception is made there.
6. Stage 3, mode E: 500, 1000, 2000, 4000. Mode W (what users get): 4000, the default. For the default both modes have to pass.

# After main changed (written before the repeated measurement)

Main now lets all three passes run when all parts fit one sheet (`NP_ALL_PASSES`), so the base of stage 3 no longer exists. The rule as built (first step 2 %,
0.85 of the iterations, 500 to 1000 iterations) is measured again on the 44 jobs, 3 seeds, against the new main, engine alone, unchanged and with the same
conditions. No other variant is tried. If a number of iterations fails, the rule goes there; if both fail, all of it goes.
2000 and 4000 are not repeated: nothing is adopted there.
