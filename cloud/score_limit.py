"""The rule of limit_rule.txt: python score_limit.py limit_old.jsonl limit_new.jsonl"""
import json
import statistics
import sys


def read(name):
    return {(r["job"], r["T"], r["seed"]): r for r in map(json.loads, open(name))}


old, new = read(sys.argv[1]), read(sys.argv[2])
print("rows:", len(old), len(new), "(186 each: the 2 jobs of the source wood are not public); not valid:", [k for d in (old, new) for k, r in d.items() if not r["valid"]])
adopted = len(old) == len(new) == 186 and all(r["valid"] for d in (old, new) for r in d.values())
for seconds in (10.0, 20.0):
    keys = [k for k in old if k in new and k[1] == seconds]
    difference = {k: new[k]["filled"] - old[k]["filled"] for k in keys}
    middle = statistics.median(difference.values())
    by_job = {j: statistics.mean(d for k, d in difference.items() if k[0] == j) for j in {k[0] for k in keys}}
    more = []
    for j in sorted(by_job):
        before, now = (statistics.median(d[k]["sheets"] for k in keys if k[0] == j) for d in (old, new))
        if now > before:
            more.append((j, before, now))
    print(f"{seconds:.0f} s: median {middle:+.2f}, mean {statistics.mean(by_job.values()):+.2f}, worst", sorted((round(d, 2), j) for j, d in by_job.items())[:3])
    print("  processor time", *(round(statistics.mean(d[k]["cpu"] for k in keys), 1) for d in (old, new)), "more sheets in the median:", more)
    adopted = adopted and middle >= -0.2 and not more
print("adopted" if adopted else "not adopted")
