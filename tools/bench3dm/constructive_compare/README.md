# Part-by-part solver: one version against another

Answers "did a version get worse?" on public jobs, with the calls and default options of the interfaces
(job preparation of the core, flags 32768 + 8192 + 16384, 8 rotations, tidy finish; not `on_nest_exact_fit`).

```
bash build_versions.sh ROOT v2.107.0.0 today=HEAD          # libraries per version, from git archive
python jobs.py ROOT/jobs --instances-py tools/validation/instances.py --strips FOLDER_WITH_STRIP_JSON
python matrix.py ROOT ROOT/work.jsonl work v2.107.0.0,today JOB,JOB 1,2     # the same work: CPU seconds, layouts
python matrix.py ROOT ROOT/3s.jsonl 3 v2.107.0.0,today JOB,JOB 1,2          # time limit of 3 s
python table.py ROOT/work.jsonl
```

`jobs.py` writes 18 generated cases (exact fit, many sheets, sheets of any shape, offcuts first, order of parts, rotation
limits, holes on and off, zero distance, inches, metres, 320 parts, 2000 points per part), with `--instances-py` the jobs
of `constructive_suite` and with `--strips` public strip sets (JSON with `items` and `strip_height`) on sheets.
`drive.py` runs one job in its own process and checks the layout with shapely on the outlines as drawn: inside the
sheet, distance kept, no overlap, rotation limits, nothing in holes when holes are off. `hash_solve` in a row is the
solver's output before the tidy finish: equal values mean the same layout bit for bit. A version that lacks a feature
(order of parts, sheets of any shape) gives `n/a`. Needs shapely; run it with a memory limit and two threads at most.
