"""Both changes together, from cloud/collision.jsonl: python cloud/summary_both.py"""
import json
import statistics as st
from pathlib import Path

from summary_rows import interval

runs = {}
for line in (Path(__file__).parent / "collision.jsonl").read_text().splitlines():
    r = json.loads(line)
    runs[r["label"], r["asked"], r["job"], r["seed"]] = r
SIDES = ("main", "rows", "on", "both")
names = list(dict.fromkeys(k[2] for k in runs))
filled = {n: {k: st.fmean(runs[k, "4000", n, s]["filled"] for s in (1, 2, 3)) for k in SIDES} for n in names}
sheets = {n: {k: st.median(runs[k, "4000", n, s]["sheets"] for s in (1, 2, 3)) for k in SIDES} for n in names}
print("\n| job | main | rows | passes | both | both - passes |\n|---|---|---|---|---|---|")
for n in names:
    if filled[n]["both"] != filled[n]["on"] or n.startswith("many"):
        print(f"| {n} | " + " | ".join(f"{filled[n][k]:.2f}" for k in SIDES) + f" | {filled[n]['both'] - filled[n]['on']:+.2f} |")
for title, group in (("many", [n for n in names if n.startswith("many")]), ("dev", [n for n in names if n.startswith("dev")]), ("all", names)):
    for a, b in (("main", "both"), ("on", "both")):
        v = [filled[n][b] - filled[n][a] for n in group]
        low, high = interval(v)
        print(f"{title}: {b} - {a} {st.fmean(v):+.2f} [{low:+.2f}, {high:+.2f}], worst {min(v):+.2f}, more sheets {sum(sheets[n][b] > sheets[n][a] for n in group)}, "
              f"time {sum(runs[a, '4000', n, s]['cpu'] for n in group for s in (1, 2, 3)):.0f} -> {sum(runs[b, '4000', n, s]['cpu'] for n in group for s in (1, 2, 3)):.0f} s")
print("not valid or incomplete:", sum(not (r["valid"] and r["complete"]) for r in runs.values()), "of", len(runs))
