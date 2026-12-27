"""Table of rows.jsonl: per job the versions side by side. python table.py FILE [FILE...]"""

import json
import statistics
import sys
from collections import defaultdict

rows = defaultdict(list)
for f in sys.argv[1:]:
    for line in open(f):
        r = json.loads(line)
        rows[(r["job"], r["version"])].append(r)
versions = sorted({v for _, v in rows}, key=lambda v: (v == "HEAD" or not v.startswith("v2."), [int(x) for x in v[1:].split(".")] if v.startswith("v2.") else [0], v))
jobs = sorted({j for j, _ in rows})
print("job".ljust(26) + "".join(v.replace(".0.0", "").rjust(22) for v in versions))
print(" " * 26 + "".join("placed sheets used cpu".rjust(22) for _ in versions))
for j in jobs:
    line = j.ljust(26)
    for v in versions:
        rs = rows.get((j, v), [])
        ok = [r for r in rs if r.get("status") == "ok"]
        if not ok:
            line += (rs[0].get("status", "?") if rs else "-").rjust(22)
            continue
        bad = sum(1 for r in ok if not r["valid"])
        cell = (
            f"{statistics.mean(r['placed'] for r in ok):.1f} {statistics.mean(r['sheets'] for r in ok):.1f} {statistics.mean(r['used'] for r in ok):.2f} {statistics.mean(r['cpu'] for r in ok):.1f}"
            + (f" !{bad}" if bad else "")
        )
        if any(r.get("seconds") for r in ok):
            cell = (
                f"{statistics.mean(r['placed'] for r in ok):.1f} {statistics.mean(r['sheets'] for r in ok):.1f} {statistics.mean(r['used'] for r in ok):.2f} +{max(r['wall'] - max(1.0, r['seconds']) for r in ok):.1f}"
                + (f" !{bad}" if bad else "")
            )
        line += cell.rjust(22)
    print(line)
