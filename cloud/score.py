"""Automatic against the best single solver of its kind: python score.py ROWS.jsonl. The rule is in HANDOVER.md."""
import collections
import json
import random
import statistics
import sys

NAMES = {"A": "Automatic", "O": "OpenNest2", "C": "Collision", "K": "Constructive", "D": "Collision, no search after it",
         "E": "Constructive, no search after it"}
rows = {}
for line in open(sys.argv[1]):
    r = json.loads(line)
    rows[r["job"], r["var"], r["T"], r["seed"]] = r
SEEDS = (1, 2, 3)
bad = [k for k, r in rows.items() if not r["valid"]]
print(len(rows), "rows, not valid:", bad)


def mean(job, var, seconds, field="filled"):
    return statistics.mean(rows[job, var, seconds, s][field] for s in SEEDS)


def pair(job, seconds):
    """The better layout of Collision and Constructive, half of the time for each."""
    best = [max((rows[job, v, seconds / 2, s] for v in "DE"), key=lambda r: (r["placed"], r["filled"])) for s in SEEDS]
    return statistics.mean(r["filled"] for r in best)


def interval(values):
    rng = random.Random(1)
    means = sorted(statistics.mean(rng.choices(values, k=len(values))) for _ in range(10000))
    return f"{statistics.mean(values):+.2f} [{means[250]:+.2f}, {means[9750]:+.2f}]"


for seconds in (20.0, 40.0):
    singles = [v for v in "OCKDE" if any(k[1] == v and k[2] == seconds for k in rows)]
    needed = [(v, seconds, s) for v in ["A", *singles] for s in SEEDS] + [(v, seconds / 2, s) for v in "DE" for s in SEEDS]
    names = {k[0] for k in rows}
    jobs = sorted(j for j in names if all((j, *n) in rows for n in needed))
    print(f"\n{seconds:.0f} s: {len(jobs)} jobs complete of {len(names)}")
    if not jobs:
        continue
    kinds = collections.defaultdict(list)
    for j in jobs:
        sheets = statistics.median(rows[j, v, seconds, s]["sheets"] for v in singles for s in SEEDS)
        kinds["one sheet" if sheets <= 1 else "several sheets"].append(j)
    best = {}
    for kind, members in kinds.items():
        print(kind, len(members), "jobs")
        for v in ["A", *singles]:
            print(f"  {NAMES[v]:34}{statistics.mean(mean(j, v, seconds) for j in members):7.2f} points"
                  f"{sum(mean(j, v, seconds, 'sheets') for j in members):8.1f} sheets{statistics.mean(mean(j, v, seconds, 'cpu') for j in members):7.1f} s")
        within = [v for v in singles if statistics.mean(mean(j, v, seconds, "cpu") for j in members) <= 1.1 * seconds]
        chosen = max(within, key=lambda v: statistics.mean(mean(j, v, seconds) for j in members))
        print("  best single solver within the time:", NAMES[chosen])
        best.update(dict.fromkeys(members, chosen))
        print("  Automatic minus it:", interval([mean(j, "A", seconds) - mean(j, chosen, seconds) for j in members]))
    difference = {j: mean(j, "A", seconds) - mean(j, best[j], seconds) for j in jobs}
    print("ALL JOBS, Automatic minus the best single solver of the kind:", interval(list(difference.values())))
    print("sheets:", sum(mean(j, "A", seconds, "sheets") for j in jobs), "against", sum(mean(j, best[j], seconds, "sheets") for j in jobs))
    print("worst jobs:", sorted((round(d, 2), j) for j, d in difference.items())[:5])
    for v in singles:
        print(f"Automatic minus {NAMES[v]} for all jobs:", interval([mean(j, "A", seconds) - mean(j, v, seconds) for j in jobs]))
    print("Automatic minus the pair at half the time each:", interval([mean(j, "A", seconds) - pair(j, seconds) for j in jobs]))
