"""Paired comparison with base: python evaluate.py results.jsonl [variant to judge]. Prints one line per number of iterations, mode and variant."""
import json
import random
import statistics as st
import sys
from collections import defaultdict

rows = {}
for line in open(sys.argv[1]):
    r = json.loads(line)
    rows[r["mode"], r["n"], r["var"], r["job"], r["seed"]] = r
print("mode iterations variant          pairs jobs  gain [95 % interval]      time   engine time  invalid  worse jobs (median sheets or parts left)")
for mode, n, var in sorted({k[:3] for k in rows}):
    if var == "base" or (len(sys.argv) > 2 and var != sys.argv[2]):
        continue
    jobs = defaultdict(list)
    for (m, k, v, job, seed), r in rows.items():
        if (m, k, v) == (mode, n, var) and (mode, n, "base", job, seed) in rows:
            jobs[job].append((rows[mode, n, "base", job, seed], r))
    pairs = [p for group in jobs.values() for p in group]
    if not pairs:
        continue
    gains = [st.mean(b["filled"] - a["filled"] for a, b in group) for group in jobs.values()]
    rng = random.Random(1)
    means = sorted(st.mean(rng.choices(gains, k=len(gains))) for _ in range(5000))
    time = sum(b["cpu"] for _, b in pairs) / sum(a["cpu"] for a, _ in pairs)
    engine = sum(b["cpu"] - b["fit_cpu"] for _, b in pairs) / sum(a["cpu"] - a["fit_cpu"] for a, _ in pairs)
    worse = [job for job, group in jobs.items() if any(st.median(b[key] for _, b in group) > st.median(a[key] for a, _ in group) for key in ("sheets", "left"))]
    invalid = sum(not r["valid"] for p in pairs for r in p)
    print(f"{mode:4} {n:10} {var:16} {len(pairs):5} {len(jobs):4}  {st.mean(gains):+.2f} [{means[125]:+.2f}, {means[4875]:+.2f}]  {time:6.3f}  {engine:6.3f}  {invalid:6}  {', '.join(worse) or 'none'}")
