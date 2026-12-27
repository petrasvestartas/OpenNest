"""Next factor of each variant from its times so far, never from its density: python factors.py pilot.jsonl.
Largest step of 0.05 for which engine time x factor + exact-fit time stays within +5 % of base, over the jobs both have."""
import json
import math
import sys
from collections import defaultdict

rows = {}
for line in open(sys.argv[1]):
    r = json.loads(line)
    rows[r["n"], r["var"], r["job"], r["seed"]] = r
sums = defaultdict(lambda: [0.0, 0.0, 0.0])
for (n, var, job, seed), r in rows.items():
    b = rows.get((n, "base", job, seed))
    if b and var != "base":
        s = sums[n, var]
        s[0] += b["cpu"]
        s[1] += r["cpu"] - r["fit_cpu"]
        s[2] += r["fit_cpu"]
for (n, var), (base, engine, fit) in sorted(sums.items()):
    now = float(var.partition("*")[2] or 1)
    print(n, var, f"{(engine + fit) / base:.3f}", f"{min(1.0, math.floor(now * (1.05 * base - fit) / engine * 20 + 1e-9) / 20):.2f}")
