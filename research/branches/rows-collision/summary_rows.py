"""Tables of cloud/collision.jsonl for the regular rows: python cloud/summary_rows.py"""
import json
import random
import statistics as st
from pathlib import Path

rows = [json.loads(line) for line in (Path(__file__).parent / "collision.jsonl").read_text().splitlines()]
runs = {(r["label"], r["asked"], r["job"], r["seed"]): r for r in rows}
SIDES = {"plain": ("main", "4000"), "rows": ("rows", "4000"), "equal": ("main", "as rows")}


def interval(values, samples=10000):
    rng = random.Random(1)
    means = sorted(st.fmean(rng.choices(values, k=len(values))) for _ in range(samples))
    return means[samples // 40], means[-1 - samples // 40]


for group in ("many", "dev"):
    names = sorted({r["job"] for r in rows if r["job"].startswith(group)}, key=[r["job"] for r in rows].index)
    print(f"\n| job | filled plain | rows | equal | rows - plain | rows - equal | sheets (median) | s plain | rows | equal | same layout as plain |\n|{'---|' * 11}")
    gains = {"plain": [], "equal": []}
    for n in names:
        of = {k: [runs[(*who, n, s)] for s in (1, 2, 3)] for k, who in SIDES.items()}
        mean = {k: st.fmean(r["filled"] for r in v) for k, v in of.items()}
        for k in gains:
            gains[k].append(mean["rows"] - mean[k])
        same = sum(a["layout"] == b["layout"] for a, b in zip(of["plain"], of["rows"]))
        print(f"| {n.split(':')[1]} | " + " | ".join(f"{mean[k]:.2f}" for k in SIDES) + f" | {gains['plain'][-1]:+.2f} | {gains['equal'][-1]:+.2f} | " +
              "/".join(f"{st.median(r['sheets'] for r in of[k]):g}" for k in SIDES) + " | " +
              " | ".join(f"{st.fmean(r['cpu'] for r in of[k]):.1f}" for k in SIDES) + f" | {same}/3 |")
    for k, v in gains.items():
        low, high = interval(v)
        print(f"\nrows - {k}: mean {st.fmean(v):+.2f} [{low:+.2f}, {high:+.2f}] over {len(v)} jobs, without the best two {st.fmean(sorted(v)[:-2]):+.2f}, worst {min(v):+.2f}")
    for k, who in SIDES.items():
        here = [r for key, r in runs.items() if key[:2] == who and key[2] in names]
        print(f"{k}: not valid {sum(not r['valid'] for r in here)}, parts left out {sum(not r['complete'] for r in here)}, of {len(here)}; {sum(r['cpu'] for r in here):.0f} s")
