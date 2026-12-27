"""Processor times and validity only, never the density: python times.py results.jsonl"""
import json
import sys
from collections import defaultdict

rows = {}
for line in open(sys.argv[1]):
    r = json.loads(line)
    rows[r["mode"], r["n"], r["var"], r["job"], r["seed"]] = r
time, base, count, invalid = defaultdict(float), defaultdict(float), defaultdict(int), defaultdict(int)
for (mode, n, var, job, seed), r in rows.items():
    b = rows.get((mode, n, "base", job, seed))
    if b:
        key = mode, n, var
        time[key] += r["cpu"]
        base[key] += b["cpu"]
        count[key] += 1
        invalid[key] += not r["valid"]
print("mode iterations variant          solves  seconds  time/base  invalid")
for key in sorted(time):
    print(f"{key[0]:4} {key[1]:10} {key[2]:16} {count[key]:6} {time[key]:8.1f}  {time[key] / base[key]:9.3f}  {invalid[key]:7}")
