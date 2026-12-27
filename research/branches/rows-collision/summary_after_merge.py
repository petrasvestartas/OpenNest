"""Tables of cloud/collision_after_merge.jsonl: main, rows, passes that go on, both. python cloud/summary_after_merge.py"""
import json
import random
import statistics as st
from pathlib import Path

SEEDS = 1, 2, 3
runs = {}
for line in (Path(__file__).parent / "collision_after_merge.jsonl").read_text().splitlines():
    r = json.loads(line)
    runs[r["label"], r["asked"], r["job"], r["seed"]] = r
names = list(dict.fromkeys(k[2] for k in runs))
MANY, DEV = [n for n in names if n.startswith("many")], [n for n in names if n.startswith("dev")]
ONE = [n for n in names if st.median(runs["main", "4000", n, s]["sheets"] for s in SEEDS) == 1]
SIDES = {"main": ("main", "4000"), "rows": ("rows", "4000"), "passes": ("on", "4000"), "both": ("both", "4000"),
         "main, time of rows": ("main", "as rows"), "passes, time of both": ("on", "as both")}


def of(side, name, field, middle=st.fmean):
    return middle(runs[(*SIDES[side], name, s)][field] for s in SEEDS)


def interval(values, samples=10000):
    rng = random.Random(1)
    means = sorted(st.fmean(rng.choices(values, k=len(values))) for _ in range(samples))
    return f"[{means[samples // 40]:+.2f}, {means[-1 - samples // 40]:+.2f}]"


print("| job | main | rows | passes | both | sheets (median) | s main | rows | passes | both |\n|" + "---|" * 10)
for n in names:
    first = list(SIDES)[:4]
    print(f"| {n} | " + " | ".join(f"{of(k, n, 'filled'):.2f}" for k in first) + " | " + "/".join(f"{of(k, n, 'sheets', st.median):g}" for k in first) + " | " +
          " | ".join(f"{of(k, n, 'cpu'):.1f}" for k in first) + " |")
print("\n| new - old | jobs | gain, points | worst job | same layouts | jobs with more sheets | s old | s new |\n|" + "---|" * 8)
for new, old, title, group in (("rows", "main", "many equal parts", MANY), ("rows", "main, time of rows", "many equal parts", MANY), ("rows", "main", "others", DEV),
                               ("passes", "main", "all", names), ("passes", "main", "one sheet", ONE), ("passes", "main", "more sheets", [n for n in names if n not in ONE]),
                               ("both", "main", "all", names), ("both", "passes", "many equal parts", MANY), ("both", "passes, time of both", "many equal parts", MANY),
                               ("both", "passes", "others", DEV)):
    if any((*SIDES[k], n, s) not in runs for k in (new, old) for n in group for s in SEEDS):
        continue
    gain = {n: of(new, n, "filled") - of(old, n, "filled") for n in group}
    worst = min(gain, key=gain.get)
    same = sum(runs[(*SIDES[new], n, s)]["layout"] == runs[(*SIDES[old], n, s)]["layout"] for n in group for s in SEEDS)
    more = sum(of(new, n, "sheets", st.median) > of(old, n, "sheets", st.median) for n in group)
    print(f"| {new} - {old} | {title} ({len(group)}) | {st.fmean(gain.values()):+.2f} {interval(list(gain.values()))} | {worst} {gain[worst]:+.2f} | "
          f"{same} of {3 * len(group)} | {more} | {sum(of(old, n, 'cpu') for n in group):.0f} | {sum(of(new, n, 'cpu') for n in group):.0f} |")
print(f"\nNot valid or parts left out: {sum(not (r['valid'] and r['complete']) for r in runs.values())} of {len(runs)}")
