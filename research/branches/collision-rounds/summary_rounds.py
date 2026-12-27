"""Tables of cloud/collision.jsonl for the number of rounds: python cloud/summary_rounds.py"""
import json
import random
import statistics as st
from pathlib import Path

ROUNDS = ("4000", "6000", "8000", "11000")
HERE = Path(__file__).parent
runs = {}
for line in (HERE / "collision.jsonl").read_text().splitlines():
    r = json.loads(line)
    if r["label"] == "main" and r["asked"] in ROUNDS:
        runs[r["asked"], r["job"], r["seed"]] = r
names = list(dict.fromkeys(k[1] for k in runs))
print(f"| job | parts | filled 4000 | 6000 | 8000 | 11000 | sheets (median) | s 4000 | 6000 | 8000 | 11000 |\n|{'---|' * 11}")
gains, spent = {k: {} for k in ROUNDS}, {k: {} for k in ROUNDS}
for n in names:
    of = {k: [runs[k, n, s] for s in (1, 2, 3)] for k in ROUNDS}
    for k in ROUNDS:
        gains[k][n] = st.fmean(r["filled"] for r in of[k]) - st.fmean(r["filled"] for r in of["4000"])
        spent[k][n] = st.fmean(r["cpu"] for r in of[k])
    print(f"| {n} | {of['4000'][0]['parts']} | {st.fmean(r['filled'] for r in of['4000']):.2f} | " + " | ".join(f"{gains[k][n]:+.2f}" for k in ROUNDS[1:]) + " | " +
          "/".join(f"{st.median(r['sheets'] for r in of[k]):g}" for k in ROUNDS) + " | " + " | ".join(f"{spent[k][n]:.1f}" for k in ROUNDS) + " |")


def interval(values, samples=10000):
    rng = random.Random(1)
    means = sorted(st.fmean(rng.choices(values, k=len(values))) for _ in range(samples))
    return f"[{means[samples // 40]:+.2f}, {means[-1 - samples // 40]:+.2f}]"


for title, group in (("all", names), ("many", [n for n in names if n.startswith("many")]), ("dev", [n for n in names if n.startswith("dev")])):
    for k in ROUNDS[1:]:
        v = [gains[k][n] for n in group]
        print(f"{title:5s} {k:>6s}: mean {st.fmean(v):+.2f} {interval(v)}, better {sum(x > 0.05 for x in v)}, worse {sum(x < -0.05 for x in v)}, worst {min(v):+.2f}, "
              f"time x{sum(spent[k][n] for n in group) / sum(spent['4000'][n] for n in group):.2f}, median per job x{st.median(spent[k][n] / spent['4000'][n] for n in group):.2f}")
bad = [k for k, r in runs.items() if not (r["valid"] and r["complete"])]
print("not valid or incomplete:", bad)
